package main

import (
	"encoding/base64"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

// Runs the real plugin exe against a stand-in Stream Deck and a simulated game log.
func TestEndToEnd(t *testing.T) {
	exe, out := os.Getenv("PLUGIN_EXE"), os.Getenv("SHOTS")
	if exe == "" {
		t.Skip()
	}
	old, err := os.ReadFile("match.jsonl")
	if err != nil {
		t.Fatal(err)
	}
	ini, err := os.ReadFile("Input.ini")
	if err != nil {
		t.Fatal(err)
	}
	root := t.TempDir()
	logs := filepath.Join(root, "DreadChromaLogger")
	cfg := filepath.Join(root, "DreadGame", "Saved", "Config", "WindowsNoEditor")
	os.MkdirAll(logs, 0o755)
	os.MkdirAll(cfg, 0o755)
	os.WriteFile(filepath.Join(logs, "chroma-20250101-000000-1.jsonl"), old, 0o644)
	iniPath := filepath.Join(cfg, "Input.ini")
	os.WriteFile(iniPath, ini, 0o644)

	var mu sync.Mutex
	img := map[string]string{}
	count, alerts := 0, 0
	conn := make(chan *websocket.Conn, 1)
	regd := make(chan map[string]string, 1)
	ln, _ := net.Listen("tcp", "127.0.0.1:0")
	go http.Serve(ln, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		c, err := (&websocket.Upgrader{}).Upgrade(w, r, nil)
		if err != nil {
			return
		}
		var m map[string]string
		c.ReadJSON(&m)
		regd <- m
		conn <- c
		for {
			var m struct {
				Event, Context string
				Payload        struct{ Image string }
			}
			if c.ReadJSON(&m) != nil {
				return
			}
			mu.Lock()
			if m.Event == "setImage" {
				img[m.Context] = m.Payload.Image
				count++
			} else if m.Event == "showAlert" {
				alerts++
			}
			mu.Unlock()
		}
	}))
	_, port, _ := net.SplitHostPort(ln.Addr().String())
	cmd := exec.Command(exe, "-port", port, "-pluginUUID", "U1", "-registerEvent", "registerPlugin", "-info", `{"application":{"platform":"windows"}}`)
	cmd.Env = append(os.Environ(), "LOCALAPPDATA="+root)
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	done := make(chan error, 1)
	go func() { done <- cmd.Wait() }()
	defer cmd.Process.Kill()
	var c *websocket.Conn
	select {
	case m := <-regd:
		if m["event"] != "registerPlugin" || m["uuid"] != "U1" {
			t.Fatalf("registration %v", m)
		}
		c = <-conn
	case <-time.After(10 * time.Second):
		t.Fatal("plugin did not register")
	}
	ids := []string{"ability1", "ability2", "ability3", "ability4", "energy", "speed", "shields", "weapons", "energyoff", "stats"}
	for _, id := range ids {
		c.WriteJSON(map[string]any{"event": "willAppear", "action": prefix + id, "context": id, "payload": map[string]any{}})
	}
	shot := func(name string) {
		mu.Lock()
		defer mu.Unlock()
		for _, id := range ids {
			b, _ := base64.StdEncoding.DecodeString(strings.TrimPrefix(img[id], "data:image/png;base64,"))
			if len(b) == 0 {
				t.Errorf("%s: no image for %s", name, id)
			}
			os.WriteFile(filepath.Join(out, name+"-"+id+".png"), b, 0o644)
		}
	}
	same := func(id string, v view) bool {
		mu.Lock()
		defer mu.Unlock()
		return img[id] == v.dataURI()
	}
	time.Sleep(700 * time.Millisecond)
	if !same("ability1", view{top: "ABILITY 1", big: "-", bottom: "NO GAME", fg: dim, back: bg, ring: -1, bars: -1}) {
		t.Error("expected NO GAME before the game runs")
	}

	// The game starts: rebind 3 and 4, open a new log and keep it open.
	s := strings.Replace(string(ini), "Key=ThumbMouseButton2,", "Key=Three,", 1)
	s = strings.Replace(s, "Key=ThumbMouseButton,", "Key=Four,", 1)
	os.WriteFile(iniPath, []byte(s), 0o644)
	os.Chtimes(iniPath, time.Now(), time.Now().Add(time.Second))
	f, _ := os.Create(filepath.Join(logs, "chroma-"+time.Now().Format("20060102-150405")+"-2.jsonl"))
	t0 := time.Now()
	f.WriteString(`{"t":0,"ev":"start","local_time":"` + t0.Format("2006-01-02T15:04:05.000") + "\"}\r\n")
	n := 0
	hud := func(a, b, x, d string) {
		g := make([]string, 132)
		for i := range g {
			g[i] = "040606"
		}
		g[cells["One"]], g[cells["Two"]], g[cells["Three"]], g[cells["Four"]] = a, b, x, d
		g[cells["W"]], g[cells["F4"]], g[cells["E"]] = "FFFFFF", "BFBFBF", "BF0000"
		n++
		h, ms := "h"+itoa(n), itoa(int(time.Since(t0).Milliseconds()))
		f.WriteString(`{"t":` + ms + `,"ev":"frame","dev":"keyboard","hash":"` + h + `","rgb":"` + strings.Join(g, "") + "\"}\r\n")
		f.WriteString(`{"t":` + ms + `,"ev":"show","dev":"keyboard","hash":"` + h + "\"}\r\n")
	}
	const R, F, C = "00FF48", "CBBC00", "0C0000"
	hud(R, R, R, R)
	time.Sleep(3 * time.Second)
	hud(F, R, F, R)
	time.Sleep(780 * time.Millisecond) // ability 1 fires 0.78 s: known from the old log as 20 s
	hud(C, R, C, R)
	time.Sleep(3500 * time.Millisecond)
	shot("cool")
	ok := false
	for r := 15; r <= 17 && !ok; r++ {
		for ring := 5; ring <= 13 && !ok; ring++ {
			ok = same("ability1", view{top: "ABILITY 1", big: itoa(r), fg: orange, back: bg, ring: ring, bars: -1})
		}
	}
	if !ok {
		t.Error("ability 1 should count down near 16 s")
	}
	if !same("ability4", view{top: "ABILITY 4", big: "READY", fg: green, back: bg, ring: 60, bars: -1}) {
		t.Error("ability 4 should be ready after rebinding")
	}
	mu.Lock()
	t.Logf("images sent %d", count)
	mu.Unlock()

	// The DLL reports a defeat: the K/D button shows it.
	f.WriteString(`{"t":` + itoa(int(time.Since(t0).Milliseconds())) + `,"ev":"match_end","id":"x","result":"defeat","team":2}` + "\r\n")
	time.Sleep(500 * time.Millisecond)
	if !same("stats", view{top: "KILLS / DEATHS", big: "0 / 0", bottom: "DEFEAT", fg: rose, back: bg, ring: -1, bars: -1}) {
		t.Error("the K/D button should show DEFEAT")
	}

	// Pressing a button while another window is active must not type anything.
	if !gameFocused() {
		c.WriteJSON(map[string]any{"event": "keyDown", "action": prefix + "ability1", "context": "ability1"})
		c.WriteJSON(map[string]any{"event": "keyUp", "action": prefix + "ability1", "context": "ability1"})
		time.Sleep(300 * time.Millisecond)
		mu.Lock()
		if alerts != 1 {
			t.Errorf("alerts %d want 1", alerts)
		}
		mu.Unlock()
	} else {
		t.Log("game has focus: key press test skipped")
	}
	if !sendKey("F12", false) { // a release only: checks Windows accepts the event layout
		t.Error("SendInput rejected the event")
	}

	f.Close() // game exits
	time.Sleep(2500 * time.Millisecond)
	if !same("ability1", view{top: "ABILITY 1", big: "-", bottom: "NO GAME", fg: dim, back: bg, ring: -1, bars: -1}) {
		t.Error("expected NO GAME after the game exits")
	}
	c.Close()
	select {
	case <-done:
	case <-time.After(3 * time.Second):
		t.Error("plugin kept running after Stream Deck closed")
	}
}

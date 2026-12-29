package main

import (
	"bytes"
	"math"
	"os"
	"strings"
	"testing"
)

func feedFile(t *testing.T, e *Engine, p string) {
	b, err := os.ReadFile(p)
	if err != nil {
		t.Skip(err)
	}
	e.NewSession()
	for _, l := range bytes.Split(b, []byte("\n")) {
		e.Feed(l)
	}
}

func TestReplayRealMatches(t *testing.T) {
	ini, err := os.ReadFile("testdata/Input.ini")
	if err != nil {
		t.Skip(err)
	}
	b := parseBinds(string(ini))
	t.Logf("binds %+v", b)
	e := NewEngine(b)
	var kills, deaths, predicted, good, none, cut int
	e.onCooldownEnd = func(s int, p, a float64, clean bool) {
		switch {
		case !clean:
			cut++
		case p == 0:
			none++
			t.Logf("ability %d: actual %.2f, no prediction", s+1, a)
		default:
			predicted++
			if math.Abs(p-a) <= 0.25 {
				good++
			} else {
				t.Logf("ability %d: predicted %.2f actual %.2f", s+1, p, a)
			}
		}
	}
	raw, _ := os.ReadFile("testdata/match.jsonl")
	e.NewSession()
	modes := map[int]int{}
	lk, ld := 0, 0
	for _, l := range bytes.Split(raw, []byte("\n")) {
		e.Feed(l)
		modes[e.Mode]++
		if e.Kills > lk {
			kills++
		}
		if e.Deaths > ld {
			deaths++
		}
		lk, ld = e.Kills, e.Deaths
	}
	t.Logf("kills %d deaths %d | cooldowns predicted %d, right %d, unknown %d, cut by respawn/animation %d | modes %v", kills, deaths, predicted, good, none, cut, modes)
	if k := bytes.Count(raw, []byte(`"show","dev":"keyboard","hash":"`+hKill)); k != kills {
		t.Errorf("kills %d want %d", kills, k)
	}
	if good*10 < predicted*8 {
		t.Errorf("only %d of %d predictions right", good, predicted)
	}
	if !e.Ab[2].Shared || !e.Ab[3].Shared {
		t.Error("abilities 3/4 on mouse buttons must be marked shared")
	}
}

// A synthetic match with all four abilities on their own keys.
func TestFourKeys(t *testing.T) {
	e := NewEngine(defaultBinds())
	hud := func(c [4]string) string {
		g := make([]string, 132)
		for i := range g {
			g[i] = "040606"
		}
		for i, k := range []string{"One", "Two", "Three", "Four"} {
			g[cells[k]] = c[i]
		}
		g[cells["F4"]], g[cells["E"]] = "7F7F7F", "0008BF"
		return strings.Join(g, "")
	}
	const R, F, C = "00FF48", "CBBC00", "0C0000"
	e.Feed([]byte(`{"t":0,"ev":"start","local_time":"2026-01-01T00:00:00.000"}`))
	n := 0
	show := func(ms int, c [4]string) {
		n++
		h := string(rune('a' + n))
		e.Feed([]byte(`{"t":` + itoa(ms) + `,"ev":"frame","dev":"keyboard","hash":"` + h + `","rgb":"` + hud(c) + `"}`))
		e.Feed([]byte(`{"t":` + itoa(ms) + `,"ev":"show","dev":"keyboard","hash":"` + h + `"}`))
	}
	show(1000, [4]string{R, R, R, R})
	show(2000, [4]string{R, R, F, R})
	show(5000, [4]string{R, R, C, F})
	show(6000, [4]string{R, R, C, C})
	show(19000, [4]string{R, R, R, C})
	show(26000, [4]string{R, R, R, R})
	show(30000, [4]string{R, R, F, F})
	show(31000, [4]string{R, R, F, C})
	if p := e.Ab[3].Predicted; math.Abs(p-20) > .01 {
		t.Errorf("ability 4 predicted %v want 20", p)
	}
	show(33000, [4]string{R, R, C, C})
	if r, ok := e.Ab[2].Remaining(e.base.Add(37e9)); !ok || math.Abs(r-10) > .01 {
		t.Errorf("ability 3 remaining %v %v want 10", r, ok)
	}
	if e.Energy != 3 || e.Mode != 1 {
		t.Errorf("energy %d mode %d", e.Energy, e.Mode)
	}
	if e.Ab[2].Shared || e.Ab[3].Shared {
		t.Error("must not be shared")
	}
}

func TestBindsRebound(t *testing.T) {
	b := parseBinds("m_localInputKeyMappings=(ActionName=\"TriggerAbilityThree\",Key=ThumbMouseButton2,bShift=False)\r\n" +
		"m_localInputKeyMappings=(ActionName=\"TriggerAbilityThree\",Key=Gamepad_FaceButton_Right,bShift=False)\r\n" +
		"m_localInputKeyMappings=(ActionName=\"TriggerAbilityThree\",Key=Three,bShift=False)\r\n" +
		"m_localInputKeyMappings=(ActionName=\"TriggerAbilityFour\",Key=ThumbMouseButton,bShift=False)\r\n")
	if b.Ability[2] != "Three" || b.Ability[3] != "ThumbMouseButton" {
		t.Errorf("%+v", b)
	}
	if e := NewEngine(b); e.Ab[3].Shared {
		t.Error("a single mouse-bound ability has Escape to itself")
	}
	for k := range cells {
		if scan[k] == 0 && k != "NumLock" {
			t.Errorf("no scan code for %s", k)
		}
	}
}

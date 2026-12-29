// Dreadnought live status for Elgato Stream Deck.
package main

import (
	"encoding/json"
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"time"

	"github.com/gorilla/websocket"
)

const prefix = "com.dreadchroma.dreadnought."

type message struct {
	Event   string `json:"event"`
	Action  string `json:"action"`
	Context string `json:"context"`
}

type button struct {
	action string
	last   string // last image sent
	next   time.Time
	held   string // Unreal key name currently pressed by this button
}

func (e *Engine) keyFor(action string) string {
	for i := 0; i < 4; i++ {
		if action == fmt.Sprintf("%sability%d", prefix, i+1) {
			return e.binds.Ability[i]
		}
		if action == prefix+modeID[i] {
			return e.binds.Energy[i]
		}
	}
	return ""
}

func main() {
	port := flag.String("port", "", "")
	uuid := flag.String("pluginUUID", "", "")
	reg := flag.String("registerEvent", "", "")
	flag.String("info", "", "")
	flag.Parse()
	if err := run(*port, *uuid, *reg); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func run(port, uuid, reg string) error {
	local := os.Getenv("LOCALAPPDATA")
	src := NewSource(filepath.Join(local, "DreadChromaLogger"),
		filepath.Join(local, "DreadGame", "Saved", "Config", "WindowsNoEditor", "Input.ini"))

	c, _, err := websocket.DefaultDialer.Dial("ws://127.0.0.1:"+port, nil)
	if err != nil {
		return err
	}
	defer c.Close()
	if err := c.WriteJSON(map[string]string{"event": reg, "uuid": uuid}); err != nil {
		return err
	}

	in := make(chan message, 64)
	go func() {
		defer close(in)
		for {
			_, b, err := c.ReadMessage()
			if err != nil {
				return
			}
			var m message
			if json.Unmarshal(b, &m) == nil {
				in <- m
			}
		}
	}()

	buttons := map[string]*button{}
	release := func(b *button) {
		if b.held != "" {
			sendKey(b.held, false)
			b.held = ""
		}
	}
	defer func() {
		for _, b := range buttons {
			release(b)
		}
	}()

	tick := time.NewTicker(50 * time.Millisecond)
	defer tick.Stop()
	for {
		select {
		case m, ok := <-in:
			if !ok {
				return nil // Stream Deck closed
			}
			b := buttons[m.Context]
			switch m.Event {
			case "willAppear":
				buttons[m.Context] = &button{action: m.Action}
			case "willDisappear":
				if b != nil {
					release(b)
					delete(buttons, m.Context)
				}
			case "keyDown":
				if b == nil {
					break
				}
				key := src.E.keyFor(b.action)
				if key == "" {
					break
				}
				if gameFocused() && sendKey(key, true) {
					b.held = key
				} else if err := c.WriteJSON(map[string]string{"event": "showAlert", "context": m.Context}); err != nil {
					return err
				}
			case "keyUp":
				if b != nil {
					release(b)
				}
			}
		case <-tick.C:
			src.Poll()
			now := time.Now()
			for ctx, b := range buttons {
				if now.Before(b.next) {
					continue
				}
				v := viewFor(src.E, b.action, now)
				if k := v.key(); k != b.last {
					b.last, b.next = k, now.Add(100*time.Millisecond) // at most 10 images a second per key
					if err := c.WriteJSON(map[string]any{"event": "setImage", "context": ctx,
						"payload": map[string]any{"image": v.dataURI(), "target": 0}}); err != nil {
						return err
					}
				}
			}
		}
	}
}

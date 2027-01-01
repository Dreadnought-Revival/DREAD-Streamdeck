package main

import (
	"testing"
	"time"
)

// The result on the K/D button comes from the DLL and lasts until the next match.
func TestResult(t *testing.T) {
	now := time.Now()
	for _, c := range []struct {
		result string
		won    bool
		phase  Phase
		want   string
	}{
		{"victory", true, Alive, "VICTORY"}, {"victory", false, Dead, "VICTORY"},
		{"defeat", false, Alive, "DEFEAT"}, {"defeat", false, Dead, "DEFEAT"}, {"defeat", false, Menu, "DEFEAT"},
		{"draw", false, Alive, "DRAW"}, {"defeat_or_draw", false, Menu, "NOT WON"},
		{"", true, Alive, "VICTORY"}, // older DLL: lighting only
		{"", false, Alive, ""}, {"unknown", false, Menu, ""}, {"unknown", true, Menu, ""}, {"left_early", false, Menu, ""},
		{"", false, Dead, "DESTROYED"}, {"defeat", true, Offline, "NO GAME"},
	} {
		e := NewEngine(defaultBinds())
		e.Phase, e.Won = c.phase, c.won
		if c.result != "" {
			e.Feed([]byte(`{"t":9,"ev":"match_end","id":"x","result":"` + c.result + `","team":2}`))
		}
		if v := viewFor(e, prefix+"stats", now); v.bottom != c.want {
			t.Errorf("%+v: got %q", c, v.bottom)
		}
	}
	e := NewEngine(defaultBinds())
	e.fresh = false
	e.Feed([]byte(`{"t":1,"ev":"match_end","result":"defeat"}`))
	hud := make([]byte, 0, 132*6)
	for i := 0; i < 132; i++ {
		hud = append(hud, "00FF48"...)
	}
	e.keyboard(now, "a", string(hud))
	if e.Result != "defeat" {
		t.Error("the ship layout right after the end must not clear the result")
	}
	e.keyboard(now, hHangar, "")
	if e.Result != "defeat" {
		t.Error("the result must stay in the hangar")
	}
	e.keyboard(now, "a", string(hud))
	if e.Result != "" {
		t.Error("the next match must clear the result")
	}
}

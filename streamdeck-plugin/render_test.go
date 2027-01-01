package main

import (
	"image"
	"image/draw"
	"image/png"
	"os"
	"testing"
	"time"
)

func TestSheet(t *testing.T) {
	now := time.Now()
	e := NewEngine(defaultBinds())
	e.Phase, e.Energy, e.Mode, e.Kills, e.Deaths = Alive, 3, 1, 5, 2
	e.Ab[0].State = Ready
	e.Ab[1] = Ability{State: Cooling, Since: now.Add(-15 * time.Second), Predicted: 40}
	e.Ab[2] = Ability{State: Cooling, Since: now.Add(-7 * time.Second)}
	e.Ab[3].State = Firing
	ids := []string{"ability1", "ability2", "ability3", "ability4", "energy", "speed", "shields", "weapons", "energyoff", "stats"}
	sheet := image.NewRGBA(image.Rect(0, 0, 150*5, 150*4))
	put := func(n int, v view) {
		draw.Draw(sheet, image.Rect(n%5*150, n/5*150, n%5*150+144, n/5*150+144), v.render(), image.Point{}, draw.Src)
	}
	for i, id := range ids {
		put(i, viewFor(e, prefix+id, now))
	}
	e.LowHull = now
	put(10, viewFor(e, prefix+"stats", now))
	e.Ab[2].Shared = true
	put(11, viewFor(e, prefix+"ability3", now))
	e.Ab[0].State = Aim
	put(12, viewFor(e, prefix+"ability1", now))
	e.Ab[1].Predicted = 10
	put(13, viewFor(e, prefix+"ability2", now))
	e.Phase = Dead
	put(14, viewFor(e, prefix+"energy", now))
	e.Phase = Menu
	put(15, viewFor(e, prefix+"ability1", now))
	e.Result = "defeat"
	put(17, viewFor(e, prefix+"stats", now))
	e.Result = "draw"
	put(18, viewFor(e, prefix+"stats", now))
	e.Result = "victory"
	put(19, viewFor(e, prefix+"stats", now))
	e.Phase = Offline
	put(16, viewFor(e, prefix+"stats", now))
	f, err := os.Create("sheet.png")
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	if err := png.Encode(f, sheet); err != nil {
		t.Fatal(err)
	}
}

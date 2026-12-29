package main

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"testing"

	xdraw "golang.org/x/image/draw"
)

// Writes the package icons when ICONS names a folder.
func TestIcons(t *testing.T) {
	dir := os.Getenv("ICONS")
	if dir == "" {
		t.Skip("ICONS not set")
	}
	save := func(name string, src image.Image, px int) {
		for _, x := range []struct {
			n int
			s string
		}{{1, ""}, {2, "@2x"}} {
			out := image.NewNRGBA(image.Rect(0, 0, px*x.n, px*x.n))
			xdraw.CatmullRom.Scale(out, out.Bounds(), src, src.Bounds(), xdraw.Src, nil)
			f, err := os.Create(filepath.Join(dir, name+x.s+".png"))
			if err != nil {
				t.Fatal(err)
			}
			if err := png.Encode(f, out); err != nil {
				t.Fatal(err)
			}
			f.Close()
		}
	}
	glyph := func(s string) image.Image { // white on transparent
		v := view{ring: 60, fg: color.RGBA{255, 255, 255, 255}, back: color.RGBA{0, 0, 0, 255}}
		m := v.render().(*image.RGBA)
		text(m, s, 72, 60, 100, color.White)
		out := image.NewNRGBA(m.Bounds())
		for y := 0; y < size; y++ {
			for x := 0; x < size; x++ {
				out.SetNRGBA(x, y, color.NRGBA{255, 255, 255, m.RGBAAt(x, y).R})
			}
		}
		return out
	}
	for id, s := range map[string]string{"ability1": "1", "ability2": "2", "ability3": "3", "ability4": "4",
		"energy": "E", "speed": "SP", "shields": "SH", "weapons": "WP", "energyoff": "0", "stats": "K"} {
		save(id, glyph(s), 20)
	}
	save("category", glyph("D"), 28)
	save("key", view{big: "-", bottom: "NO GAME", fg: dim, back: bg, ring: -1, bars: -1}.render(), 72)
	save("plugin", view{big: "DN", fg: orange, back: bg, ring: 42, bars: -1}.render(), 256)
}

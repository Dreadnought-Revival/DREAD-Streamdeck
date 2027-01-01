package main

import (
	"bytes"
	"encoding/base64"
	"fmt"
	"image"
	"image/color"
	"image/draw"
	"image/png"
	"math"
	"strings"
	"time"

	"golang.org/x/image/font"
	"golang.org/x/image/font/gofont/gobold"
	"golang.org/x/image/font/opentype"
	"golang.org/x/image/math/fixed"
)

var (
	modeID    = [4]string{"speed", "shields", "weapons", "energyoff"}
	modeName  = [4]string{"SPEED", "SHIELDS", "WEAPONS", "OFF"}
	modeColor = [4]color.RGBA{{255, 214, 0, 255}, {60, 130, 255, 255}, {255, 70, 60, 255}, {225, 225, 225, 255}}

	bg     = color.RGBA{14, 17, 22, 255}
	dim    = color.RGBA{120, 128, 140, 255}
	white  = color.RGBA{240, 242, 245, 255}
	green  = color.RGBA{0, 225, 90, 255}
	amber  = color.RGBA{255, 200, 0, 255}
	orange = color.RGBA{255, 120, 40, 255}
	red    = color.RGBA{200, 30, 30, 255}
	rose   = color.RGBA{255, 80, 70, 255}
	track  = color.RGBA{45, 50, 60, 255}
)

const size = 144

// view is everything one button shows; equal views give equal images.
type view struct {
	top, big, bottom string
	fg, back         color.RGBA
	ring             int // 0..60 lit segments, -1 = no ring
	bars             int // 0..5 lit blocks, -1 = none
}

func (v view) key() string { return fmt.Sprintf("%+v", v) }

func viewFor(e *Engine, action string, now time.Time) view {
	id := strings.TrimPrefix(action, prefix)
	v := view{fg: dim, back: bg, ring: -1, bars: -1}
	name := map[string]string{"energy": "ENERGY", "stats": "KILLS / DEATHS",
		"speed": "SPEED", "shields": "SHIELDS", "weapons": "WEAPONS", "energyoff": "ENERGY OFF"}[id]
	slot := -1
	if strings.HasPrefix(id, "ability") && len(id) == 8 {
		slot = int(id[7] - '1')
		name = "ABILITY " + id[7:]
	}
	v.top = name
	if id == "stats" && e.Phase != Offline { // score stays visible after the match
		v.fg, v.big = white, fmt.Sprintf("%d / %d", e.Kills, e.Deaths)
		switch {
		case e.Result == "victory" || e.Result == "" && e.Won:
			v.fg, v.bottom = green, "VICTORY"
		case e.Result == "defeat":
			v.fg, v.bottom = rose, "DEFEAT"
		case e.Result == "draw":
			v.fg, v.bottom = amber, "DRAW"
		case e.Result == "defeat_or_draw": // the lighting cannot tell which
			v.fg, v.bottom = amber, "NOT WON"
		case e.Phase == Alive && now.Sub(e.LowHull) < 3*time.Second:
			v.back, v.bottom = red, "LOW HULL"
		case e.Phase == Dead:
			v.bottom = "DESTROYED"
		}
		return v
	}
	switch e.Phase {
	case Offline:
		v.big, v.bottom = "-", "NO GAME"
		return v
	case Menu:
		v.big, v.bottom = "-", "HANGAR"
		return v
	case Dead:
		v.big, v.bottom = "-", "DESTROYED"
		return v
	}
	switch {
	case slot >= 0 && slot < 4:
		a := &e.Ab[slot]
		if a.Shared {
			v.big, v.bottom = "?", "SET A KEY"
			return v
		}
		switch a.State {
		case Ready:
			v.fg, v.big, v.ring = green, "READY", 60
		case Aim:
			v.fg, v.big, v.ring = white, "AIM", 60
		case Firing:
			v.fg, v.big, v.ring = amber, "ACTIVE", 60
		case Cooling:
			v.fg = orange
			if r, ok := a.Remaining(now); !ok { // first use: count up instead
				v.big, v.bottom, v.ring = fmt.Sprintf("+%d", int(now.Sub(a.Since).Seconds())), "LEARNING", 0
			} else if r == 0 {
				v.big, v.ring = "...", 60
			} else {
				v.big = fmt.Sprint(int(math.Ceil(r)))
				v.ring = int(60 * (1 - r/a.Predicted))
			}
		default:
			v.big = "-"
		}
	case id == "energy":
		if e.Energy < 0 {
			v.big = "-"
			return v
		}
		v.fg, v.bars = white, e.Energy
		v.big = [6]string{"EMPTY", "<5%", "5%+", "20%+", "35%+", "50%+"}[e.Energy]
		if e.Mode >= 0 {
			v.fg, v.bottom = modeColor[e.Mode], modeName[e.Mode]
		}
	default:
		for i, m := range modeID {
			if id == m {
				v.fg, v.big = modeColor[i], "OFF"
				if e.Mode == i {
					v.big = "ON"
					v.back = color.RGBA{modeColor[i].R / 3, modeColor[i].G / 3, modeColor[i].B / 3, 255}
				} else if i == 3 {
					v.big = "-"
				} else {
					v.fg = dim
				}
			}
		}
	}
	return v
}

var faces = func() map[int]font.Face {
	f, err := opentype.Parse(gobold.TTF)
	if err != nil {
		panic(err)
	}
	m := map[int]font.Face{}
	for s := 12; s <= 60; s += 2 {
		m[s], _ = opentype.NewFace(f, &opentype.FaceOptions{Size: float64(s), DPI: 72, Hinting: font.HintingFull})
	}
	return m
}()

func text(img draw.Image, s string, mid, max, width int, c color.Color) {
	if s == "" {
		return
	}
	sz := max
	for sz > 12 && font.MeasureString(faces[sz], s).Ceil() > width {
		sz -= 2
	}
	w := font.MeasureString(faces[sz], s)
	d := font.Drawer{Dst: img, Src: image.NewUniform(c), Face: faces[sz],
		Dot: fixed.Point26_6{X: (fixed.I(size) - w) / 2, Y: fixed.I(mid) + fixed.Int26_6(float64(sz)*0.36*64)}}
	d.DrawString(s)
}

func (v view) render() image.Image {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	draw.Draw(img, img.Bounds(), image.NewUniform(v.back), image.Point{}, draw.Src)
	if v.ring >= 0 {
		ring(img, v.ring, v.fg)
		text(img, strings.TrimPrefix(v.top, "ABILITY "), 40, 22, 60, dim)
		text(img, v.big, 76, 50, 92, v.fg)
		text(img, v.bottom, 106, 14, 84, dim)
		return img
	}
	text(img, v.top, 22, 20, 132, dim)
	text(img, v.big, 70, 48, 128, v.fg)
	if v.bars >= 0 {
		for i := 0; i < 5; i++ {
			c := track
			if i < v.bars {
				c = v.fg
			}
			draw.Draw(img, image.Rect(14+i*24, 98, 34+i*24, 110), image.NewUniform(c), image.Point{}, draw.Src)
		}
	}
	text(img, v.bottom, 126, 20, 132, white)
	return img
}

// ring draws a smooth circle filled clockwise from the top.
func ring(img *image.RGBA, lit int, c color.RGBA) {
	const outer, inner = 68.0, 58.0
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			dx, dy := float64(x)+.5-size/2, float64(y)+.5-size/2
			r := math.Hypot(dx, dy)
			a := math.Min(outer-r, r-inner) + .5
			if a <= 0 {
				continue
			}
			a = math.Min(a, 1)
			ang := math.Atan2(dx, -dy) / (2 * math.Pi)
			if ang < 0 {
				ang++
			}
			col := track
			if ang*60 < float64(lit) {
				col = c
			}
			o := img.RGBAAt(x, y)
			mix := func(p, q uint8) uint8 { return uint8(float64(p)*(1-a) + float64(q)*a) }
			img.SetRGBA(x, y, color.RGBA{mix(o.R, col.R), mix(o.G, col.G), mix(o.B, col.B), 255})
		}
	}
}

func (v view) png() []byte {
	var b bytes.Buffer
	_ = png.Encode(&b, v.render())
	return b.Bytes()
}

func (v view) dataURI() string {
	return "data:image/png;base64," + base64.StdEncoding.EncodeToString(v.png())
}

package main

// Decodes the lighting log written by the RzChromaSDK64.dll logger into live
// ship state. Colours and frame hashes were taken from the game's own files.

import (
	"encoding/json"
	"math"
	"time"
)

type Phase int

const (
	Offline Phase = iota
	Menu
	Alive
	Dead
)

type AState int

const (
	Unknown AState = iota
	Ready
	Aim
	Firing
	Cooling
)

func (s AState) String() string {
	return [...]string{"-", "READY", "TARGET", "FIRING", "COOLDOWN"}[s]
}

var palette = map[string]AState{
	"00FF48": Ready, "00FF1E": Aim, "008F11": Aim, "000700": Aim,
	"CBBC00": Firing, "0C0000": Cooling,
}

// First unique frame of each full-keyboard animation (one hit = one event).
const (
	hKill   = "f2ca1bb24e17f4e7"
	hDeath  = "1cc08e41bfbdc39f"
	hWin    = "328032922acde0f7"
	hHangar = "2fba99bc497042af"
	hLow    = "1320f114d8226e2f" // mousepad
)

const (
	redraw  = 150 * time.Millisecond // state changes this close to a redraw have unreliable timing
	fireTol = 0.15                   // seconds; firing times within this are the same ability
)

// learned is one ability as recognised by how long it fires.
type learned struct {
	fire  float64
	cools []float64 // last two clean cooldowns
	used  time.Time
}

func (l *learned) predict() float64 { // the longer of the last two: ignores one-off early resets
	m := 0.0
	for _, c := range l.cools {
		m = math.Max(m, c)
	}
	return m
}

type Ability struct {
	State     AState
	Since     time.Time
	Shared    bool    // shares its light with another ability, so timing is unusable
	Predicted float64 // seconds, 0 = not known yet
	fireStart time.Time
	fireClean bool
	fire      float64 // 0 = unknown
	coolClean bool
	memory    []*learned
}

// Remaining returns the estimated seconds left; ok is false when unknown.
func (a *Ability) Remaining(now time.Time) (float64, bool) {
	if a.State != Cooling || a.Predicted == 0 {
		return 0, false
	}
	return math.Max(0, a.Predicted-now.Sub(a.Since).Seconds()), true
}

func (a *Ability) find(fire float64) *learned {
	var best *learned
	for _, l := range a.memory {
		d := math.Abs(l.fire - fire)
		if d <= fireTol && (best == nil || d < math.Abs(best.fire-fire)) {
			best = l
		}
	}
	return best
}

type Engine struct {
	Phase         Phase
	Ab            [4]Ability
	Energy        int // 0..5, -1 unknown
	Mode          int // 0 speed, 1 shields, 2 weapons, 3 off, -1 unknown
	Kills, Deaths int
	Won           bool
	LowHull       time.Time

	binds    Binds
	frames   map[string]string
	base     time.Time
	lastInit time.Time
	overlay  time.Time // start of the animation currently hiding the keys
	fresh    bool      // next HUD frame starts a new match

	replaying bool // reading old logs, possibly made with other key bindings

	onCooldownEnd func(slot int, predicted, actual float64, clean bool) // tests only
}

func NewEngine(b Binds) *Engine {
	e := &Engine{Energy: -1, Mode: -1, fresh: true, frames: map[string]string{}}
	e.SetBinds(b)
	return e
}

func (e *Engine) SetBinds(b Binds) {
	e.binds = b
	n := 0
	for _, k := range b.Ability {
		if _, ok := cells[k]; !ok {
			n++
		}
	}
	for i, k := range b.Ability {
		_, ok := cells[k]
		e.Ab[i].Shared = !ok && n > 1
	}
}

type line struct {
	T     int64  `json:"t"`
	Ev    string `json:"ev"`
	Dev   string `json:"dev"`
	Hash  string `json:"hash"`
	RGB   string `json:"rgb"`
	Local string `json:"local_time"`
}

// NewSession is called before reading another log file.
func (e *Engine) NewSession() {
	e.frames = map[string]string{}
	e.base, e.lastInit, e.overlay = time.Time{}, time.Time{}, time.Time{}
	e.Phase, e.Energy, e.Mode, e.fresh = Menu, -1, -1, true
	e.clearAbilities()
}

func (e *Engine) clearAbilities() {
	for i := range e.Ab {
		a := &e.Ab[i]
		a.State, a.Predicted, a.fire, a.fireClean, a.coolClean = Unknown, 0, 0, false, false
	}
}

func (e *Engine) Feed(raw []byte) {
	var l line
	if json.Unmarshal(raw, &l) != nil {
		return
	}
	t := e.base.Add(time.Duration(l.T) * time.Millisecond)
	switch l.Ev {
	case "start":
		if b, err := time.ParseInLocation("2006-01-02T15:04:05.000", l.Local, time.Local); err == nil {
			e.base = b
		}
	case "init", "uninit":
		e.lastInit = t
	case "frame":
		if l.Dev == "keyboard" {
			e.frames[l.Hash] = l.RGB
		}
	case "show":
		if l.Dev == "keyboard" {
			e.keyboard(t, l.Hash, e.frames[l.Hash])
		} else if l.Dev == "mousepad" && l.Hash == hLow {
			e.LowHull = t
		}
	}
}

func cell(rgb string, key string, fallback int) string {
	i, ok := cells[key]
	if !ok {
		i = fallback
	}
	if i < 0 || len(rgb) < i*6+6 {
		return ""
	}
	return rgb[i*6 : i*6+6]
}

func (e *Engine) keyboard(t time.Time, hash, rgb string) {
	switch hash {
	case hKill:
		e.Kills++
	case hDeath:
		e.Deaths++
		e.Phase = Dead
		e.clearAbilities()
	case hWin:
		e.Won = true
	case hHangar:
		e.Phase, e.fresh = Menu, true
		e.Energy, e.Mode = -1, -1
		e.clearAbilities()
	}

	const esc = 1 // abilities without a keyboard key light up Escape
	var st [4]AState
	for i := range st {
		st[i] = palette[cell(rgb, e.binds.Ability[i], esc)]
	}
	if st[0] == Unknown || st[1] == Unknown { // an animation, not the HUD layer
		if e.overlay.IsZero() {
			e.overlay = t
		}
		return
	}
	if e.fresh {
		e.fresh, e.Kills, e.Deaths, e.Won = false, 0, 0, false
	}
	e.Phase = Alive
	for i := range st {
		e.ability(i, st[i], t)
	}
	e.energy(rgb)
	e.overlay = time.Time{}
}

func (e *Engine) ability(i int, s AState, t time.Time) {
	a := &e.Ab[i]
	if s == a.State {
		return
	}
	prev, since := a.State, a.Since
	clean := t.Sub(e.lastInit) > redraw // false when the change was hidden by an animation or respawn
	a.State, a.Since = s, t
	if a.Shared {
		return
	}
	switch s {
	case Firing:
		a.fireStart, a.fireClean, a.fire = t, clean, 0
	case Cooling:
		a.Predicted, a.coolClean = 0, clean && prev == Firing
		if prev != Firing || !a.fireClean {
			a.fire = 0
			return
		}
		if clean {
			a.fire = t.Sub(a.fireStart).Seconds()
			if l := a.find(a.fire); l != nil {
				a.Predicted, l.used = l.predict(), t
			}
			return
		}
		// The end of firing was hidden: pick the known ability that fits the gap.
		var best *learned
		for _, l := range a.memory {
			end := a.fireStart.Add(time.Duration(l.fire * float64(time.Second)))
			if !e.overlay.IsZero() && end.After(e.overlay.Add(-redraw)) && end.Before(t.Add(redraw)) &&
				(best == nil || l.used.After(best.used)) {
				best = l
			}
		}
		if best != nil {
			a.Since = a.fireStart.Add(time.Duration(best.fire * float64(time.Second)))
			a.Predicted, best.used = best.predict(), t
		}
	case Ready:
		if prev != Cooling {
			return
		}
		cool := t.Sub(since).Seconds()
		if e.onCooldownEnd != nil {
			e.onCooldownEnd(i, a.Predicted, cool, clean)
		}
		_, own := cells[e.binds.Ability[i]] // Escape may have been shared when an old log was made
		if clean && a.coolClean && a.fire > 0 && cool >= 1 && (own || !e.replaying) {
			l := a.find(a.fire)
			if l == nil {
				l = &learned{fire: a.fire}
				a.memory = append(a.memory, l)
			}
			l.used = t
			l.cools = append(l.cools, cool)
			if len(l.cools) > 2 {
				l.cools = l.cools[len(l.cools)-2:]
			}
		}
	}
}

func (e *Engine) energy(rgb string) {
	switch cell(rgb, e.binds.Energy[3], cells["F4"]) { // "off" key is white: brightness = level
	case "FFFFFF":
		e.Energy = 5
	case "BFBFBF":
		e.Energy = 4
	case "7F7F7F":
		e.Energy = 3
	case "3F3F3F":
		e.Energy = 2
	case "020202":
		e.Energy = 1
	case "000000":
		e.Energy = 0
	}
	c := cell(rgb, e.binds.Wheel, cells["E"])
	if len(c) != 6 || c == "000000" {
		return
	}
	r, g, b := c[0:2] != "00", c[2:4] > "01", c[4:6] > "01" // the game's yellow/red carry a stray 01
	switch {
	case r && g && b:
		e.Mode = 3
	case r && g:
		e.Mode = 0
	case b:
		e.Mode = 1
	case r:
		e.Mode = 2
	}
}

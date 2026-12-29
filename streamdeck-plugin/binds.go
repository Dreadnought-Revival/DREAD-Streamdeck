package main

import (
	"regexp"
	"strings"
)

// Binds holds Unreal key names, e.g. "One", "F1", "ThumbMouseButton2".
type Binds struct {
	Ability [4]string
	Energy  [4]string // speed, shields, weapons, off
	Wheel   string
}

func defaultBinds() Binds {
	return Binds{
		Ability: [4]string{"One", "Two", "Three", "Four"},
		Energy:  [4]string{"F1", "F2", "F3", "F4"},
		Wheel:   "E",
	}
}

var bindRe = regexp.MustCompile(`(?m)^m_localInputKeyMappings=\(ActionName="([^"]+)",Key=(\w+)`)

func parseBinds(ini string) Binds {
	b := defaultBinds()
	target := map[string]*string{
		"TriggerAbilityOne": &b.Ability[0], "TriggerAbilityTwo": &b.Ability[1],
		"TriggerAbilityThree": &b.Ability[2], "TriggerAbilityFour": &b.Ability[3],
		"OnFeat1": &b.Energy[0], "OnFeat2": &b.Energy[1], "OnFeat3": &b.Energy[2], "OnFeat4": &b.Energy[3],
		"Open EnergyWheel": &b.Wheel,
	}
	onKeyboard := map[string]bool{}
	set := map[string]bool{}
	for _, m := range bindRe.FindAllStringSubmatch(ini, -1) {
		p, key := target[m[1]], m[2]
		if p == nil || key == "None" || strings.HasPrefix(key, "Gamepad") || strings.HasPrefix(key, "XboxType") {
			continue
		}
		_, kb := cells[key]
		if !set[m[1]] || (kb && !onKeyboard[m[1]]) { // first binding wins, keyboard beats mouse
			*p, set[m[1]], onKeyboard[m[1]] = key, true, kb
		}
	}
	return b
}

// cells maps Unreal key names to positions in the 6x22 lighting grid.
var cells = func() map[string]int {
	m := map[string]int{}
	row := func(r, c int, names string) {
		for i, n := range strings.Fields(names) {
			m[n] = r*22 + c + i
		}
	}
	row(0, 3, "F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 F11 F12")
	row(1, 1, "Tilde One Two Three Four Five Six Seven Eight Nine Zero Hyphen Equals BackSpace Insert Home PageUp NumLock Divide Multiply Subtract")
	row(2, 1, "Tab Q W E R T Y U I O P LeftBracket RightBracket Backslash Delete End PageDown NumPadSeven NumPadEight NumPadNine Add")
	row(3, 1, "CapsLock A S D F G H J K L Semicolon Apostrophe")
	row(3, 14, "Enter")
	row(3, 18, "NumPadFour NumPadFive NumPadSix")
	row(4, 1, "LeftShift")
	row(4, 3, "Z X C V B N M Comma Period Slash")
	row(4, 14, "RightShift")
	row(4, 16, "Up")
	row(4, 18, "NumPadOne NumPadTwo NumPadThree")
	row(5, 1, "LeftControl")
	row(5, 3, "LeftAlt")
	row(5, 7, "SpaceBar")
	row(5, 11, "RightAlt")
	row(5, 14, "RightControl Left Down Right")
	row(5, 19, "NumPadZero Decimal")
	return m
}()

// scan maps Unreal key names to PC scan codes; 0x100 marks extended keys.
var scan = map[string]uint16{
	"One": 0x02, "Two": 0x03, "Three": 0x04, "Four": 0x05, "Five": 0x06, "Six": 0x07, "Seven": 0x08, "Eight": 0x09,
	"Nine": 0x0A, "Zero": 0x0B, "Hyphen": 0x0C, "Equals": 0x0D, "BackSpace": 0x0E, "Tab": 0x0F, "Q": 0x10, "W": 0x11,
	"E": 0x12, "R": 0x13, "T": 0x14, "Y": 0x15, "U": 0x16, "I": 0x17, "O": 0x18, "P": 0x19, "LeftBracket": 0x1A,
	"RightBracket": 0x1B, "Enter": 0x1C, "LeftControl": 0x1D, "A": 0x1E, "S": 0x1F, "D": 0x20, "F": 0x21, "G": 0x22,
	"H": 0x23, "J": 0x24, "K": 0x25, "L": 0x26, "Semicolon": 0x27, "Apostrophe": 0x28, "Tilde": 0x29, "LeftShift": 0x2A,
	"Backslash": 0x2B, "Z": 0x2C, "X": 0x2D, "C": 0x2E, "V": 0x2F, "B": 0x30, "N": 0x31, "M": 0x32, "Comma": 0x33,
	"Period": 0x34, "Slash": 0x35, "RightShift": 0x36, "Multiply": 0x37, "LeftAlt": 0x38, "SpaceBar": 0x39, "CapsLock": 0x3A,
	"F1": 0x3B, "F2": 0x3C, "F3": 0x3D, "F4": 0x3E, "F5": 0x3F, "F6": 0x40, "F7": 0x41, "F8": 0x42, "F9": 0x43, "F10": 0x44,
	"F11": 0x57, "F12": 0x58, "NumPadSeven": 0x47, "NumPadEight": 0x48, "NumPadNine": 0x49, "Subtract": 0x4A,
	"NumPadFour": 0x4B, "NumPadFive": 0x4C, "NumPadSix": 0x4D, "Add": 0x4E, "NumPadOne": 0x4F, "NumPadTwo": 0x50,
	"NumPadThree": 0x51, "NumPadZero": 0x52, "Decimal": 0x53, "Divide": 0x135, "RightControl": 0x11D, "RightAlt": 0x138,
	"Insert": 0x152, "Delete": 0x153, "Home": 0x147, "End": 0x14F, "PageUp": 0x149, "PageDown": 0x151,
	"Up": 0x148, "Down": 0x150, "Left": 0x14B, "Right": 0x14D,
}

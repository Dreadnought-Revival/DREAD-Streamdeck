package main

import (
	"path/filepath"
	"strings"
	"unsafe"

	"golang.org/x/sys/windows"
)

var (
	user32    = windows.NewLazySystemDLL("user32.dll")
	sendInput = user32.NewProc("SendInput")
)

// logInUse reports whether the game still has its log open for writing.
func logInUse(p string) bool {
	n, err := windows.UTF16PtrFromString(p)
	if err != nil {
		return false
	}
	h, err := windows.CreateFile(n, windows.GENERIC_READ, windows.FILE_SHARE_READ, nil, windows.OPEN_EXISTING, 0, 0)
	if err != nil {
		return err == windows.ERROR_SHARING_VIOLATION
	}
	windows.CloseHandle(h)
	return false
}

// gameFocused reports whether the active window belongs to Dreadnought.
func gameFocused() bool {
	var pid uint32
	if _, err := windows.GetWindowThreadProcessId(windows.GetForegroundWindow(), &pid); err != nil || pid == 0 {
		return false
	}
	h, err := windows.OpenProcess(windows.PROCESS_QUERY_LIMITED_INFORMATION, false, pid)
	if err != nil {
		return false
	}
	defer windows.CloseHandle(h)
	b := make([]uint16, 1024)
	n := uint32(len(b))
	if windows.QueryFullProcessImageName(h, 0, &b[0], &n) != nil {
		return false
	}
	return strings.HasPrefix(strings.ToLower(filepath.Base(windows.UTF16ToString(b[:n]))), "dreadgame")
}

// input mirrors the 64-bit INPUT structure (40 bytes).
type input struct {
	kind uint32
	_    uint32
	data [32]byte
}

func sendKey(name string, down bool) bool {
	var in input
	if x, ok := map[string]uint32{"ThumbMouseButton": 1, "ThumbMouseButton2": 2}[name]; ok {
		m := (*struct {
			dx, dy            int32
			data, flags, time uint32
			extra             uintptr
		})(unsafe.Pointer(&in.data))
		m.data, m.flags = x, 0x80 // MOUSEEVENTF_XDOWN
		if !down {
			m.flags = 0x100
		}
	} else if sc, ok := scan[name]; ok {
		in.kind = 1
		k := (*struct {
			vk, scan    uint16
			flags, time uint32
			extra       uintptr
		})(unsafe.Pointer(&in.data))
		k.scan, k.flags = sc&0xFF, 8 // KEYEVENTF_SCANCODE
		if sc&0x100 != 0 {
			k.flags |= 1
		}
		if !down {
			k.flags |= 2
		}
	} else {
		return false
	}
	n, _, _ := sendInput.Call(1, uintptr(unsafe.Pointer(&in)), unsafe.Sizeof(in))
	return n == 1
}

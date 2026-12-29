package main

import (
	"bytes"
	"io"
	"os"
	"path/filepath"
	"sort"
	"time"
)

// Source follows the newest logger file and the game's key bindings.
type Source struct {
	E        *Engine
	dir, ini string
	path     string
	f        *os.File
	rest     []byte
	buf      []byte
	iniTime  time.Time
	nextScan time.Time
	running  bool
}

const historyFiles = 10 // older logs replayed at start-up to relearn cooldowns

func NewSource(dir, ini string) *Source {
	s := &Source{E: NewEngine(defaultBinds()), dir: dir, ini: ini, buf: make([]byte, 1<<16)}
	s.loadBinds()
	s.E.replaying = true
	files := s.logs()
	if len(files) > historyFiles {
		files = files[len(files)-historyFiles:]
	}
	for _, p := range files {
		s.open(p)
		s.drain()
	}
	s.E.replaying = false
	s.checkRunning()
	return s
}

// logs returns the logger files, oldest first (the name holds the date).
func (s *Source) logs() []string {
	m, _ := filepath.Glob(filepath.Join(s.dir, "chroma-*.jsonl"))
	sort.Strings(m)
	return m
}

func (s *Source) open(p string) {
	f, err := os.Open(p)
	if err != nil {
		return
	}
	if s.f != nil {
		s.f.Close()
	}
	s.f, s.path, s.rest = f, p, nil
	s.E.NewSession()
}

func (s *Source) drain() {
	if s.f == nil {
		return
	}
	for {
		n, err := s.f.Read(s.buf)
		s.rest = append(s.rest, s.buf[:n]...)
		for {
			i := bytes.IndexByte(s.rest, '\n')
			if i < 0 {
				break
			}
			s.E.Feed(s.rest[:i])
			s.rest = s.rest[i+1:]
		}
		if err != nil || n == 0 {
			if err != nil && err != io.EOF {
				s.f.Close()
				s.f, s.path = nil, ""
			}
			return
		}
	}
}

func (s *Source) loadBinds() {
	st, err := os.Stat(s.ini)
	if err != nil || st.ModTime().Equal(s.iniTime) {
		return
	}
	if b, err := os.ReadFile(s.ini); err == nil {
		s.iniTime = st.ModTime()
		if nb := parseBinds(string(b)); nb != s.E.binds {
			s.E.SetBinds(nb)
		}
	}
}

func (s *Source) checkRunning() {
	r := s.path != "" && logInUse(s.path)
	if !r {
		s.E.Phase = Offline
	} else if s.E.Phase == Offline {
		s.E.Phase = Menu
	}
	s.running = r
}

func (s *Source) Poll() {
	now := time.Now()
	if now.After(s.nextScan) {
		s.nextScan = now.Add(2 * time.Second)
		s.loadBinds()
		if l := s.logs(); len(l) > 0 && l[len(l)-1] != s.path {
			s.drain()
			s.open(l[len(l)-1])
		}
		s.checkRunning()
	}
	if s.running {
		s.drain()
	}
}

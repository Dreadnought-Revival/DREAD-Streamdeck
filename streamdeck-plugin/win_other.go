//go:build !windows

package main

func logInUse(string) bool      { return true }
func gameFocused() bool         { return false }
func sendKey(string, bool) bool { return false }

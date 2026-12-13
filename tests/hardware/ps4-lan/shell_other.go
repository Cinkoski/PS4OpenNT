//go:build !windows

package main

import (
	"context"
	"errors"

	"golang.org/x/crypto/ssh"
)

func (*server) runShell(context.Context, ssh.Channel, string, *terminalSize, <-chan terminalSize) error {
	return errors.New("the LiberNT shell requires Windows")
}

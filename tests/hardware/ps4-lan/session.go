// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"context"
	"errors"
	"fmt"
	"time"

	"github.com/pkg/sftp"
	"golang.org/x/crypto/ssh"
)

type terminalSize struct {
	columns, rows uint32
}

func (size terminalSize) valid() bool {
	return size.columns > 0 && size.columns <= 1024 && size.rows > 0 && size.rows <= 512
}

type sessionAction func(context.Context, <-chan terminalSize) error

func (s *server) handleSession(ch ssh.Channel, reqs <-chan *ssh.Request) error {
	var size *terminalSize
	for req := range reqs {
		var data struct{ Text string }
		var action sessionAction
		switch req.Type {
		case "pty-req":
			var pty struct {
				Term                         string
				Columns, Rows, Width, Height uint32
				Modes                        string
			}
			if s.full && size == nil && ssh.Unmarshal(req.Payload, &pty) == nil {
				terminal := terminalSize{pty.Columns, pty.Rows}
				if terminal.valid() {
					size = &terminal
					if err := req.Reply(true, nil); err != nil {
						return err
					}
					continue
				}
			}
		case "exec":
			if ssh.Unmarshal(req.Payload, &data) == nil && data.Text != "" {
				action = func(ctx context.Context, changes <-chan terminalSize) error {
					probeCtx, cancel := context.WithTimeout(ctx, 45*time.Second)
					err := s.execute(probeCtx, data.Text, ch, ch.Stderr())
					cancel()
					if s.full && errors.Is(err, errUnknownCommand) {
						return s.runShell(ctx, ch, data.Text, size, changes)
					}
					return err
				}
			}
		case "shell":
			if s.full && len(req.Payload) == 0 {
				action = func(ctx context.Context, changes <-chan terminalSize) error {
					return s.runShell(ctx, ch, "", size, changes)
				}
			}
		case "subsystem":
			if s.full && size == nil && ssh.Unmarshal(req.Payload, &data) == nil && data.Text == "sftp" {
				action = func(context.Context, <-chan terminalSize) error {
					fs, err := sftp.NewServer(ch, sftp.WithServerWorkingDirectory(s.root))
					if err != nil {
						return err
					}
					return fs.Serve()
				}
			}
		}
		if err := req.Reply(action != nil, nil); err != nil {
			return err
		}
		if action != nil {
			return runSessionAction(ch, reqs, size != nil, action)
		}
	}
	return nil
}

func runSessionAction(ch ssh.Channel, reqs <-chan *ssh.Request, pty bool, action sessionAction) error {
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	changes := make(chan terminalSize, 1)
	done := make(chan error, 1)
	go func() { done <- action(ctx, changes) }()
	for {
		select {
		case err := <-done:
			var status uint32
			if err != nil {
				status = 1
				var exit interface{ ExitCode() int }
				if errors.As(err, &exit) && exit.ExitCode() != -1 {
					status = uint32(exit.ExitCode())
				} else {
					fmt.Fprintln(ch.Stderr(), err)
				}
			}
			_, err = ch.SendRequest("exit-status", false, ssh.Marshal(struct{ Status uint32 }{status}))
			return err
		case req, ok := <-reqs:
			if !ok {
				cancel()
				return <-done
			}
			accepted := false
			if pty && req.Type == "window-change" {
				var window struct{ Columns, Rows, Width, Height uint32 }
				size := terminalSize{}
				if ssh.Unmarshal(req.Payload, &window) == nil {
					size = terminalSize{window.Columns, window.Rows}
				}
				if size.valid() {
					select {
					case <-changes:
					default:
					}
					changes <- size
					accepted = true
				}
			}
			if err := req.Reply(accepted, nil); err != nil {
				cancel()
				_ = ch.Close()
				<-done
				return err
			}
		}
	}
}

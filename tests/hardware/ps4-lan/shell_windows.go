// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"context"
	"errors"
	"fmt"
	"io"
	"log"
	"os"
	"os/exec"
	"path/filepath"
	"syscall"
	"time"
	"unsafe"

	"golang.org/x/crypto/ssh"
	"golang.org/x/sys/windows"
)

var createPseudoConsole = windows.NewLazySystemDLL("kernel32.dll").NewProc("CreatePseudoConsole")

func (s *server) runShell(ctx context.Context, ch ssh.Channel, command string,
	size *terminalSize, changes <-chan terminalSize) error {
	path := filepath.Join(s.windows, "system32", "cmd.exe")
	line := windows.EscapeArg(path) + " /d"
	if command != "" {
		// cmd.exe parses the /s /c tail itself, not as argv escaped for the C runtime.
		line += ` /s /c "` + command + `"`
	}
	if size != nil {
		return s.runPTY(ctx, ch, path, line, *size, changes)
	}
	cmd := exec.CommandContext(ctx, path)
	cmd.SysProcAttr = &syscall.SysProcAttr{CmdLine: line, CreationFlags: windows.CREATE_NO_WINDOW}
	cmd.Dir, cmd.Stdout, cmd.Stderr = s.root, ch, ch.Stderr()
	cmd.WaitDelay = 5 * time.Second
	input, err := cmd.StdinPipe()
	if err != nil {
		return err
	}
	defer input.Close()
	if err := cmd.Start(); err != nil {
		return err
	}
	go copyShellInput(input, ch)
	return cmd.Wait()
}

func copyShellInput(input io.WriteCloser, ch ssh.Channel) {
	defer input.Close()
	if _, err := io.Copy(input, ch); err != nil && !errors.Is(err, os.ErrClosed) &&
		!errors.Is(err, windows.ERROR_BROKEN_PIPE) {
		log.Printf("shell input: %v", err)
	}
}

func (s *server) runPTY(ctx context.Context, ch ssh.Channel, path, line string,
	size terminalSize, changes <-chan terminalSize) (err error) {
	inputRead, inputWrite, err := os.Pipe()
	if err != nil {
		return err
	}
	defer inputRead.Close()
	defer inputWrite.Close()
	outputRead, outputWrite, err := os.Pipe()
	if err != nil {
		return err
	}
	defer outputRead.Close()
	defer outputWrite.Close()

	if err := createPseudoConsole.Find(); err != nil {
		return err
	}
	var console unsafe.Pointer
	coord := uintptr(size.columns) | uintptr(size.rows)<<16
	result, _, _ := createPseudoConsole.Call(coord, inputRead.Fd(), outputWrite.Fd(), 0, uintptr(unsafe.Pointer(&console)))
	if int32(result) < 0 {
		return fmt.Errorf("CreatePseudoConsole failed: HRESULT 0x%08x", uint32(result))
	}
	if console == nil {
		return errors.New("CreatePseudoConsole did not return a console handle")
	}
	handle := windows.Handle(uintptr(console))
	inputRead.Close()
	outputWrite.Close()

	// ClosePseudoConsole can wait for the output pipe to drain.
	outputDone := make(chan error, 1)
	go func() {
		defer outputRead.Close()
		_, err := io.Copy(ch, outputRead)
		outputDone <- err
	}()
	defer func() {
		inputWrite.Close()
		windows.ClosePseudoConsole(handle)
		if outputErr := <-outputDone; err == nil {
			err = outputErr
		}
	}()

	process, err := startConsoleProcess(path, line, s.root, console)
	if err != nil {
		return err
	}
	defer windows.CloseHandle(process)
	go copyShellInput(inputWrite, ch)
	exited := make(chan error, 1)
	go func() { exited <- waitConsoleProcess(process) }()
	for {
		select {
		case err := <-exited:
			return err
		case <-ctx.Done():
			if err := windows.TerminateProcess(process, 1); err != nil {
				select {
				case <-exited:
				default:
					return fmt.Errorf("terminate disconnected shell: %w", err)
				}
			} else {
				<-exited
			}
			return ctx.Err()
		case size := <-changes:
			err := windows.ResizePseudoConsole(handle, windows.Coord{X: int16(size.columns), Y: int16(size.rows)})
			if err != nil {
				log.Printf("resize shell console: %v", err)
			}
		}
	}
}

func startConsoleProcess(path, line, dir string, console unsafe.Pointer) (windows.Handle, error) {
	app, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return 0, err
	}
	command, err := windows.UTF16PtrFromString(line)
	if err != nil {
		return 0, err
	}
	directory, err := windows.UTF16PtrFromString(dir)
	if err != nil {
		return 0, err
	}
	attrs, err := windows.NewProcThreadAttributeList(1)
	if err != nil {
		return 0, err
	}
	defer attrs.Delete()
	if err := attrs.Update(windows.PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, console, unsafe.Sizeof(console)); err != nil {
		return 0, err
	}
	var startup windows.StartupInfoEx
	startup.Cb = uint32(unsafe.Sizeof(startup))
	startup.ProcThreadAttributeList = attrs.List()
	var info windows.ProcessInformation
	if err := windows.CreateProcess(app, command, nil, nil, false, windows.EXTENDED_STARTUPINFO_PRESENT,
		nil, directory, &startup.StartupInfo, &info); err != nil {
		return 0, err
	}
	windows.CloseHandle(info.Thread)
	return info.Process, nil
}

type consoleExit uint32

func (status consoleExit) Error() string { return fmt.Sprintf("cmd.exe exit status %d", status) }
func (status consoleExit) ExitCode() int { return int(status) }

func waitConsoleProcess(process windows.Handle) error {
	if state, err := windows.WaitForSingleObject(process, windows.INFINITE); err != nil {
		return err
	} else if state != windows.WAIT_OBJECT_0 {
		return fmt.Errorf("wait for cmd.exe: unexpected wait status 0x%x", state)
	}
	var code uint32
	if err := windows.GetExitCodeProcess(process, &code); err != nil {
		return err
	}
	if code != 0 {
		return consoleExit(code)
	}
	return nil
}

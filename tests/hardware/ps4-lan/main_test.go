// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"crypto/ed25519"
	"crypto/rand"
	"errors"
	"io"
	"net"
	"net/netip"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"

	"github.com/pkg/sftp"
	"golang.org/x/crypto/ssh"
)

func TestSameSubnetUsesReceivingInterface(t *testing.T) {
	mustAddr := netip.MustParseAddr
	addresses := []net.Addr{
		&net.IPNet{IP: net.IPv4(192, 168, 18, 23), Mask: net.CIDRMask(23, 32)},
		&net.IPNet{IP: net.IPv4(10, 0, 0, 23), Mask: net.CIDRMask(24, 32)},
	}
	local := mustAddr("192.168.18.23")
	if !sameSubnet(local, mustAddr("192.168.19.2"), addresses) {
		t.Fatal("a peer on the receiving /23 was rejected")
	}
	for _, peer := range []string{"192.168.20.2", "10.0.0.2"} {
		if sameSubnet(local, mustAddr(peer), addresses) {
			t.Errorf("accepted unrelated peer %s", peer)
		}
	}
}

func TestFullAccessMarker(t *testing.T) {
	dir := t.TempDir()
	marker := filepath.Join(dir, "full-access")
	if enabled, err := fullAccessEnabled(dir); enabled || err != nil {
		t.Fatalf("no marker: enabled=%t, err=%v", enabled, err)
	}
	if err := os.Mkdir(marker, 0700); err != nil {
		t.Fatal(err)
	}
	if enabled, err := fullAccessEnabled(dir); enabled || err == nil {
		t.Fatalf("directory marker: enabled=%t, err=%v", enabled, err)
	}
	if err := os.Remove(marker); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(marker, nil, 0600); err != nil {
		t.Fatal(err)
	}
	if enabled, err := fullAccessEnabled(dir); !enabled || err != nil {
		t.Fatalf("regular marker: enabled=%t, err=%v", enabled, err)
	}
}

func testKey(t *testing.T) ssh.Signer {
	t.Helper()
	_, key, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	signer, err := ssh.NewSignerFromKey(key)
	if err != nil {
		t.Fatal(err)
	}
	return signer
}

func testSSH(t *testing.T, s *server, authorized bool) (*ssh.Client, error) {
	t.Helper()
	hostKey, allowedKey := testKey(t), testKey(t)
	s.config = serverConfig(allowedKey.PublicKey())
	s.config.AddHostKey(hostKey)
	listener, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { listener.Close() })
	done := make(chan error, 1)
	go func() {
		conn, err := listener.Accept()
		if err == nil {
			err = s.handle(conn)
		}
		done <- err
	}()
	signer := allowedKey
	if !authorized {
		signer = testKey(t)
	}
	conn, err := net.DialTimeout("tcp4", listener.Addr().String(), 5*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	if err := conn.SetDeadline(time.Now().Add(15 * time.Second)); err != nil {
		conn.Close()
		t.Fatal(err)
	}
	t.Cleanup(func() {
		conn.Close()
		select {
		case <-done:
		case <-time.After(5 * time.Second):
			t.Error("SSH handler did not stop after the connection closed")
		}
	})
	c, channels, requests, err := ssh.NewClientConn(conn, listener.Addr().String(), &ssh.ClientConfig{
		User: user, Auth: []ssh.AuthMethod{ssh.PublicKeys(signer)},
		HostKeyCallback: ssh.FixedHostKey(hostKey.PublicKey()),
	})
	if err != nil {
		return nil, err
	}
	return ssh.NewClient(c, channels, requests), nil
}

func TestFullAccessRejectsWrongKey(t *testing.T) {
	if c, err := testSSH(t, &server{full: true}, false); err == nil {
		c.Close()
		t.Fatal("server accepted an unauthorized key")
	}
}

func TestRestrictedModeRejectsShellAndSFTP(t *testing.T) {
	c, err := testSSH(t, &server{}, true)
	if err != nil {
		t.Fatal(err)
	}
	s, err := c.NewSession()
	if err != nil {
		t.Fatal(err)
	}
	if err := s.Shell(); err == nil {
		t.Fatal("restricted server accepted a shell")
	}
	s.Close()
	if fs, err := sftp.NewClient(c); err == nil {
		fs.Close()
		t.Fatal("restricted server accepted SFTP")
	}
	s, err = c.NewSession()
	if err != nil {
		t.Fatal(err)
	}
	if out, err := s.Output("help"); err != nil || string(out) != commands {
		t.Fatalf("help: %q, err=%v", out, err)
	}
}

func TestFullAccessTransfersFilesAndStillRunsProbes(t *testing.T) {
	root := t.TempDir()
	c, err := testSSH(t, &server{root: root, full: true}, true)
	if err != nil {
		t.Fatal(err)
	}
	fs, err := sftp.NewClient(c)
	if err != nil {
		t.Fatal(err)
	}
	defer fs.Close()
	if err := fs.Mkdir("transfer"); err != nil {
		t.Fatal(err)
	}
	payload := bytes.Repeat([]byte{0x00, 0x7f, 0xff, '\r', '\n'}, 30000)
	file, err := fs.Create("transfer/upload.dat")
	if err != nil {
		t.Fatal(err)
	}
	_, writeErr := file.Write(payload)
	if closeErr := file.Close(); writeErr != nil || closeErr != nil {
		t.Fatalf("upload: %v, close: %v", writeErr, closeErr)
	}
	if err := fs.Rename("transfer/upload.dat", "transfer/probe.dat"); err != nil {
		t.Fatal(err)
	}
	local, err := os.ReadFile(filepath.Join(root, "transfer", "probe.dat"))
	if err != nil || !bytes.Equal(local, payload) {
		t.Fatalf("unexpected on-disk SFTP upload (%d bytes): %v", len(local), err)
	}
	file, err = fs.Open("transfer/probe.dat")
	if err != nil {
		t.Fatal(err)
	}
	remote, readErr := io.ReadAll(file)
	if closeErr := file.Close(); readErr != nil || closeErr != nil || !bytes.Equal(remote, payload) {
		t.Fatalf("unexpected SFTP download (%d bytes): read=%v close=%v", len(remote), readErr, closeErr)
	}
	s, err := c.NewSession()
	if err != nil {
		t.Fatal(err)
	}
	if out, err := s.Output("help"); err != nil || !bytes.Contains(out, []byte(commands)) ||
		!bytes.Contains(out, []byte("SFTP")) {
		t.Fatalf("help while SFTP is connected: %q, err=%v", out, err)
	}
}

func TestWindowsShellAndExec(t *testing.T) {
	if runtime.GOOS != "windows" {
		t.Skip("requires Windows cmd.exe and ConPTY")
	}
	c, err := testSSH(t, &server{root: t.TempDir(), windows: os.Getenv("SystemRoot"), full: true}, true)
	if err != nil {
		t.Fatal(err)
	}
	s, err := c.NewSession()
	if err != nil {
		t.Fatal(err)
	}
	out, err := s.Output(`echo "direct & quoted" & exit /b 23`)
	var exit *ssh.ExitError
	if !errors.As(err, &exit) || exit.ExitStatus() != 23 || !strings.Contains(string(out), `"direct & quoted"`) {
		t.Fatalf("exec: output=%q, err=%v", out, err)
	}
	s, err = c.NewSession()
	if err != nil {
		t.Fatal(err)
	}
	if err := s.RequestPty("xterm", 24, 80, nil); err != nil {
		t.Fatal(err)
	}
	var terminal bytes.Buffer
	s.Stdout, s.Stdin = &terminal, strings.NewReader("echo [console] %OS%\r\nexit /b 19\r\n")
	if err := s.Shell(); err != nil {
		t.Fatal(err)
	}
	if err := s.Wait(); !errors.As(err, &exit) || exit.ExitStatus() != 19 ||
		!strings.Contains(terminal.String(), "[console] "+os.Getenv("OS")) {
		t.Fatalf("interactive: output=%q, err=%v", terminal.String(), err)
	}
}

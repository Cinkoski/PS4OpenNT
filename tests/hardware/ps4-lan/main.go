// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bufio"
	"bytes"
	"context"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"net"
	"net/netip"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"

	"golang.org/x/crypto/ssh"
)

const user = "ps4-test"

const commands = `help      List commands
net       DHCP and Ethernet settings
vsync     Run the WDDM VSync probe
gpustats  Run the WDDM utilization probe
boot-log  Read lastboot.log
gpu-log   Read Windows\ps4gpu.log
d3d9-log  Read the last D3D9 probe log
`

var errUnknownCommand = errors.New("unknown command; use help")

type server struct {
	config      *ssh.ServerConfig
	tests       string
	windows     string
	root        string
	full        bool
	runningTest chan struct{}
}

func main() {
	if err := run(); err != nil {
		log.Fatal(err)
	}
}

func run() error {
	listen := flag.String("listen", "", "private DHCP IPv4 address (SSH port 2222)")
	auto := flag.Bool("auto", false, "start without prompting and admit only peers on a directly connected private IPv4 subnet")
	flag.Parse()
	if *auto && *listen != "" {
		return fmt.Errorf("-auto and -listen are mutually exclusive")
	}
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	dir := filepath.Dir(exe)
	full := false
	if *auto {
		f, err := os.OpenFile(filepath.Join(dir, "server.log"), os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0600)
		if err != nil {
			return fmt.Errorf("open server.log: %w", err)
		}
		// Keep the log open for main's fatal startup diagnostics.
		log.SetOutput(f)
		full, err = fullAccessEnabled(dir)
		if err != nil {
			return err
		}
	}
	host, err := os.ReadFile(filepath.Join(dir, "host_key"))
	if err != nil {
		return err
	}
	signer, err := ssh.ParsePrivateKey(host)
	if err != nil {
		return fmt.Errorf("host_key: %w", err)
	}
	public, err := os.ReadFile(filepath.Join(dir, "allowed_key.pub"))
	if err != nil {
		return err
	}
	key, _, options, rest, err := ssh.ParseAuthorizedKey(public)
	if err != nil {
		return fmt.Errorf("allowed_key.pub: %w", err)
	}
	if key.Type() != ssh.KeyAlgoED25519 || len(options) != 0 || len(bytes.TrimSpace(rest)) != 0 {
		return fmt.Errorf("allowed_key.pub must contain one Ed25519 key")
	}
	if !*auto && *listen == "" {
		fmt.Print("Enter the PS4 Ethernet IPv4 address from ipconfig: ")
		line, err := bufio.NewReader(os.Stdin).ReadString('\n')
		if err != nil {
			return fmt.Errorf("read listen address: %w", err)
		}
		*listen = strings.TrimSpace(line)
	}
	ip := netip.IPv4Unspecified()
	if !*auto {
		ip, err = netip.ParseAddr(*listen)
		if err != nil || !ip.Is4() || (!ip.IsPrivate() && !ip.IsLoopback()) {
			return fmt.Errorf("listen address must be a private or loopback IPv4 address")
		}
	}
	windows := os.Getenv("SystemRoot")
	if runtime.GOOS == "windows" && !filepath.IsAbs(windows) {
		return fmt.Errorf("SystemRoot must be an absolute path")
	}
	s := &server{
		config:      serverConfig(key),
		tests:       filepath.Dir(dir),
		windows:     windows,
		root:        filepath.VolumeName(windows) + string(filepath.Separator),
		full:        full,
		runningTest: make(chan struct{}, 1),
	}
	s.config.AddHostKey(signer)
	l, err := net.Listen("tcp4", netip.AddrPortFrom(ip, 2222).String())
	if err != nil {
		return err
	}
	defer l.Close()
	log.Printf("Listening on %s (local subnet only: %t; shell and SFTP: %t); host key %s",
		l.Addr(), *auto, s.full, ssh.FingerprintSHA256(signer.PublicKey()))
	clients := make(chan struct{}, 8)
	for {
		conn, err := l.Accept()
		if err != nil {
			return err
		}
		peer := conn.RemoteAddr().(*net.TCPAddr).AddrPort().Addr().Unmap()
		if *auto {
			local := conn.LocalAddr().(*net.TCPAddr).AddrPort().Addr().Unmap()
			if !local.IsPrivate() || !peer.IsPrivate() {
				conn.Close()
				continue
			}
			addresses, err := net.InterfaceAddrs()
			if err != nil {
				log.Printf("enumerate LAN interfaces: %v", err)
			}
			if err != nil || !sameSubnet(local, peer, addresses) {
				conn.Close()
				continue
			}
		} else if !peer.IsPrivate() && !peer.IsLoopback() {
			conn.Close()
			continue
		}
		select {
		case clients <- struct{}{}:
			go func() {
				defer func() { <-clients }()
				if err := s.handle(conn); err != nil {
					log.Printf("%s: %v", conn.RemoteAddr(), err)
				}
			}()
		default:
			conn.Close()
		}
	}
}

func fullAccessEnabled(dir string) (bool, error) {
	info, err := os.Lstat(filepath.Join(dir, "full-access"))
	if errors.Is(err, os.ErrNotExist) {
		return false, nil
	}
	if err != nil {
		return false, fmt.Errorf("check full-access marker: %w", err)
	}
	if !info.Mode().IsRegular() {
		return false, fmt.Errorf("full-access marker must be a regular file")
	}
	return true, nil
}

func serverConfig(key ssh.PublicKey) *ssh.ServerConfig {
	return &ssh.ServerConfig{
		MaxAuthTries:            2,
		PublicKeyAuthAlgorithms: []string{ssh.KeyAlgoED25519},
		PublicKeyCallback: func(conn ssh.ConnMetadata, candidate ssh.PublicKey) (*ssh.Permissions, error) {
			if conn.User() != user || !bytes.Equal(key.Marshal(), candidate.Marshal()) {
				return nil, fmt.Errorf("key not authorized")
			}
			return nil, nil
		},
	}
}

func sameSubnet(local, peer netip.Addr, addresses []net.Addr) bool {
	for _, address := range addresses {
		prefix, err := netip.ParsePrefix(address.String())
		if err == nil && prefix.Addr() == local && prefix.Contains(peer) {
			return true
		}
	}
	return false
}

func (s *server) handle(conn net.Conn) error {
	defer conn.Close()
	if err := conn.SetDeadline(time.Now().Add(10 * time.Second)); err != nil {
		return err
	}
	c, channels, requests, err := ssh.NewServerConn(conn, s.config)
	if err != nil {
		return err
	}
	defer c.Close()
	deadline := time.Time{}
	if !s.full {
		deadline = time.Now().Add(60 * time.Second)
	}
	if err := conn.SetDeadline(deadline); err != nil {
		return err
	}
	go ssh.DiscardRequests(requests)
	slots := make(chan struct{}, 4)
	var sessions sync.WaitGroup
	for ch := range channels {
		if ch.ChannelType() != "session" {
			_ = ch.Reject(ssh.UnknownChannelType, "only session channels are supported")
			continue
		}
		select {
		case slots <- struct{}{}:
		default:
			_ = ch.Reject(ssh.ResourceShortage, "too many sessions")
			continue
		}
		session, reqs, err := ch.Accept()
		if err != nil {
			<-slots
			log.Printf("%s: accept session: %v", conn.RemoteAddr(), err)
			continue
		}
		sessions.Go(func() {
			defer func() { <-slots }()
			defer session.Close()
			if err := s.handleSession(session, reqs); err != nil {
				log.Printf("%s: session: %v", conn.RemoteAddr(), err)
			}
		})
	}
	sessions.Wait()
	return nil
}

func (s *server) execute(ctx context.Context, command string, stdout, stderr io.Writer) error {
	var path, arg string
	switch command {
	case "help":
		_, err := io.WriteString(stdout, commands)
		if err == nil && s.full {
			_, err = io.WriteString(stdout, "Also available: Windows cmd.exe (shell and exec) and SFTP.\n")
		}
		return err
	case "boot-log":
		path = filepath.Join(filepath.Dir(s.windows), "lastboot.log")
	case "gpu-log":
		path = filepath.Join(s.windows, "ps4gpu.log")
	case "d3d9-log":
		path = filepath.Join(s.tests, "dxdiag-d3d9-probe.log")
	case "net":
		path, arg = filepath.Join(s.windows, "system32", "ipconfig.exe"), "/all"
	case "vsync":
		path, arg = filepath.Join(s.tests, "wddmuitest.exe"), "--vsync"
	case "gpustats":
		path, arg = filepath.Join(s.tests, "wddmuitest.exe"), "--gpustats"
	default:
		return errUnknownCommand
	}
	if arg == "" {
		f, err := os.Open(path)
		if err != nil {
			return err
		}
		defer f.Close()
		const maxLog = 4 << 20
		n, err := io.Copy(stdout, io.LimitReader(f, maxLog+1))
		if n > maxLog {
			return fmt.Errorf("log exceeded 4 MiB")
		}
		return err
	}
	select {
	case s.runningTest <- struct{}{}:
		defer func() { <-s.runningTest }()
	default:
		return fmt.Errorf("another command is running")
	}
	cmd := exec.CommandContext(ctx, path, arg)
	cmd.Dir, cmd.Stdout, cmd.Stderr = s.tests, stdout, stderr
	cmd.WaitDelay = 5 * time.Second
	err := cmd.Run()
	if ctx.Err() != nil {
		return fmt.Errorf("command timed out: %w", ctx.Err())
	}
	return err
}

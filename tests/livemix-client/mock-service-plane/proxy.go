package main

import (
	"bufio"
	"crypto/tls"
	"fmt"
	"log"
	"net"
	"net/http"
	"net/http/httptest"
	"strings"
)

// TLSProxy 是测试专用的本地 HTTP CONNECT 代理：
// 客户端把固定域名（capcut-mate / assets / autosubrt）的 HTTPS 请求经代理发出，
// 代理用测试证书完成 TLS 终止后直接交给 mock Server 处理，全程不访问外网。
type TLSProxy struct {
	server       *Server
	tlsConfig    *tls.Config
	allowedHosts map[string]bool
}

func NewTLSProxy(server *Server, certFile, keyFile string) (*TLSProxy, error) {
	cert, err := tls.LoadX509KeyPair(certFile, keyFile)
	if err != nil {
		return nil, err
	}
	return &TLSProxy{
		server:    server,
		tlsConfig: &tls.Config{Certificates: []tls.Certificate{cert}},
		allowedHosts: map[string]bool{
			"capcut-mate.jcaigc.cn": true,
			"assets.gogoshine.com":  true,
			"autosubrt.jcaigc.cn":   true,
		},
	}, nil
}

func (p *TLSProxy) Serve(ln net.Listener) error {
	for {
		conn, err := ln.Accept()
		if err != nil {
			return err
		}
		go p.handle(conn)
	}
}

func (p *TLSProxy) handle(conn net.Conn) {
	defer conn.Close()
	reader := bufio.NewReader(conn)
	req, err := http.ReadRequest(reader)
	if err != nil {
		return
	}
	if req.Method != http.MethodConnect {
		_, _ = conn.Write([]byte("HTTP/1.1 405 Method Not Allowed\r\nConnection: close\r\n\r\n"))
		return
	}
	host := req.Host
	if h, _, splitErr := net.SplitHostPort(req.Host); splitErr == nil {
		host = h
	}
	host = strings.ToLower(host)
	if !p.allowedHosts[host] {
		_, _ = conn.Write([]byte("HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n"))
		return
	}
	if _, err := conn.Write([]byte("HTTP/1.1 200 Connection Established\r\n\r\n")); err != nil {
		return
	}
	tlsConn := tls.Server(conn, p.tlsConfig)
	if err := tlsConn.Handshake(); err != nil {
		return
	}
	defer tlsConn.Close()

	// 每个 CONNECT 隧道处理一个请求后关闭；客户端发现 Connection: close 会重新建连。
	tlsReader := bufio.NewReader(tlsConn)
	inner, err := http.ReadRequest(tlsReader)
	if err != nil {
		return
	}
	if p.server.listenAddr != "" {
		inner.Host = p.server.listenAddr
	}
	inner.RemoteAddr = conn.RemoteAddr().String()
	rec := httptest.NewRecorder()
	p.server.ServeHTTP(rec, inner)
	resp := rec.Result()
	resp.Close = true
	resp.Header.Set("Connection", "close")
	if err := resp.Write(tlsConn); err != nil {
		log.Printf("proxy: write response failed: %v", err)
	}
}

func (p *TLSProxy) String() string {
	return fmt.Sprintf("TLSProxy(%d hosts)", len(p.allowedHosts))
}

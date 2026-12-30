// Command mock-service-plane 是 LiveMix 客户端测试专用的本地 mock 网关。
//
// 只模拟客户端测试实际用到的接口：LLM 选片/翻译（Chat Completions + SSE）、
// 豆包 ASR 异步任务与同步识别、/v1/models；同时提供请求账本、配置覆盖与故障注入。
// 仅用于离线测试：服务只监听回环地址，不得携带任何真实 API Key。
package main

import (
	"context"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"os/signal"
	"syscall"
	"time"
)

func main() {
	var (
		listen      = flag.String("listen", "127.0.0.1:18080", "监听地址（仅建议回环地址）")
		faultsFile  = flag.String("faults", "", "启动时加载的故障注入 JSON 文件（数组或 {\"faults\":[...]}）")
		asrPolls    = flag.Int("asr-polls", 1, "异步 ASR 任务在返回结果前返回 processing 的轮询次数")
		llmContent  = flag.String("llm-content", "", "覆盖 chat/completions 返回的内容（默认按提示词自动生成）")
		verbose     = flag.Bool("verbose", false, "打印每个业务请求日志")
		proxyListen = flag.String("proxy-listen", "", "本地 TLS MITM 代理监听地址（如 127.0.0.1:18081；留空关闭）")
		tlsCert     = flag.String("tls-cert", "", "代理 TLS 证书文件")
		tlsKey      = flag.String("tls-key", "", "代理 TLS 私钥文件")
	)
	flag.Parse()

	srv := NewServer(Config{
		ASRPolls:   *asrPolls,
		LLMContent: *llmContent,
		Verbose:    *verbose,
	})
	if *faultsFile != "" {
		if err := srv.LoadFaultsFile(*faultsFile); err != nil {
			log.Fatalf("加载故障配置失败: %v", err)
		}
	}

	httpServer := &http.Server{
		Addr:              *listen,
		Handler:           srv,
		ReadHeaderTimeout: 10 * time.Second,
	}

	ln, err := net.Listen("tcp", *listen)
	if err != nil {
		log.Fatalf("监听 %s 失败: %v", *listen, err)
	}
	srv.setListenAddr(ln.Addr().String())
	log.Printf("mock-service-plane listening on http://%s", ln.Addr().String())

	if *proxyListen != "" {
		if *tlsCert == "" || *tlsKey == "" {
			log.Fatalf("启用 -proxy-listen 时需要 -tls-cert 与 -tls-key")
		}
		proxy, err := NewTLSProxy(srv, *tlsCert, *tlsKey)
		if err != nil {
			log.Fatalf("创建 TLS 代理失败: %v", err)
		}
		proxyLn, err := net.Listen("tcp", *proxyListen)
		if err != nil {
			log.Fatalf("代理监听 %s 失败: %v", *proxyListen, err)
		}
		log.Printf("mock TLS proxy listening on %s (%s)", proxyLn.Addr().String(), proxy)
		go func() {
			if err := proxy.Serve(proxyLn); err != nil {
				log.Printf("TLS proxy stopped: %v", err)
			}
		}()
	}

	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	go func() {
		<-ctx.Done()
		shutdownCtx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
		defer cancel()
		_ = httpServer.Shutdown(shutdownCtx)
	}()

	if err := httpServer.Serve(ln); err != nil && !errors.Is(err, http.ErrServerClosed) {
		log.Fatalf("server error: %v", err)
	}
}

// LoadFaultsFile 从 JSON 文件加载初始故障列表。
func (s *Server) LoadFaultsFile(path string) error {
	data, err := os.ReadFile(path)
	if err != nil {
		return err
	}
	var wrapper struct {
		Faults []Fault `json:"faults"`
	}
	if trimmed := firstNonSpace(data); len(data) > 0 && trimmed == '{' {
		if err := json.Unmarshal(data, &wrapper); err != nil {
			return fmt.Errorf("解析故障文件失败: %w", err)
		}
		return s.SetFaults(wrapper.Faults)
	}
	var list []Fault
	if err := json.Unmarshal(data, &list); err != nil {
		return fmt.Errorf("解析故障文件失败: %w", err)
	}
	return s.SetFaults(list)
}

func firstNonSpace(b []byte) byte {
	for _, c := range b {
		if c == ' ' || c == '\n' || c == '\r' || c == '\t' {
			continue
		}
		return c
	}
	return 0
}

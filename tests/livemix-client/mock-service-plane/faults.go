package main

import (
	"context"
	"fmt"
	"net/http"
	"strings"
	"time"
)

// Fault 描述一条故障注入规则。
//
// Path 支持精确匹配或尾部通配符："*" 匹配全部；"/v1/audio/*" 匹配该前缀。
// Skip 表示跳过前 N 个匹配请求；Times=0 表示不限次数。
// Action 为 status | delay | hang | disconnect | malformed | truncate。
type Fault struct {
	ID          string            `json:"id"`
	Method      string            `json:"method"`
	Path        string            `json:"path"`
	Skip        int               `json:"skip"`
	Times       int               `json:"times"`
	Action      string            `json:"action"`
	Status      int               `json:"status"`
	Headers     map[string]string `json:"headers,omitempty"`
	Body        string            `json:"body,omitempty"`
	ContentType string            `json:"content_type,omitempty"`
	DelayMS     int               `json:"delay_ms,omitempty"`
	HangMS      int               `json:"hang_ms,omitempty"`
	Truncate    int               `json:"truncate_bytes,omitempty"`

	// 运行时统计，由 Server 在锁内维护。
	Seen    int `json:"seen"`
	Applied int `json:"applied"`
}

func validateFault(f *Fault) error {
	if f.Method == "" {
		f.Method = "*"
	}
	if f.Path == "" {
		f.Path = "*"
	}
	switch f.Action {
	case "status", "delay", "hang", "disconnect", "malformed", "truncate":
	default:
		return fmt.Errorf("fault %q: 不支持的 action %q", f.ID, f.Action)
	}
	if f.Skip < 0 || f.Times < 0 || f.DelayMS < 0 || f.HangMS < 0 || f.Truncate < 0 {
		return fmt.Errorf("fault %q: skip/times/delay_ms/hang_ms/truncate_bytes 不能为负数", f.ID)
	}
	if f.Status < 0 || f.Status > 599 {
		return fmt.Errorf("fault %q: status 超出范围", f.ID)
	}
	return nil
}

func (f *Fault) match(method, path string) bool {
	if f.Method != "" && f.Method != "*" && !strings.EqualFold(f.Method, method) {
		return false
	}
	return matchPattern(f.Path, path)
}

func matchPattern(pattern, value string) bool {
	if pattern == "" || pattern == "*" {
		return true
	}
	if strings.HasSuffix(pattern, "*") {
		return strings.HasPrefix(value, strings.TrimSuffix(pattern, "*"))
	}
	return pattern == value
}

// matchFault 在锁内挑选第一个可应用且尚未耗尽的匹配规则。
func (s *Server) matchFault(method, path string) *Fault {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, f := range s.faults {
		if !f.match(method, path) {
			continue
		}
		f.Seen++
		if f.Seen <= f.Skip {
			continue
		}
		if f.Times > 0 && f.Applied >= f.Times {
			continue
		}
		f.Applied++
		copyFault := *f
		return &copyFault
	}
	return nil
}

// applyFault 执行故障动作。返回 true 表示请求已经被处理，不再进入正常路由；
// 返回 false 表示已注入延迟等前置动作，需要继续正常处理。
func (s *Server) applyFault(w *statusRecorder, r *http.Request, f *Fault) bool {
	addFaultHeaders(w, f)
	switch f.Action {
	case "delay":
		if f.DelayMS > 0 && !sleepContext(r.Context(), time.Duration(f.DelayMS)*time.Millisecond) {
			return true
		}
		return false
	case "status":
		status := f.Status
		if status == 0 {
			status = http.StatusInternalServerError
		}
		ct := f.ContentType
		if ct == "" {
			ct = "application/json"
		}
		body := f.Body
		if body == "" {
			body = `{"error":{"message":"mock injected fault","type":"mock_fault"}}`
		}
		w.Header().Set("Content-Type", ct)
		w.WriteHeader(status)
		_, _ = w.Write([]byte(body))
		return true
	case "malformed":
		status := f.Status
		if status == 0 {
			status = http.StatusOK
		}
		w.Header().Set("Content-Type", "application/json")
		w.WriteHeader(status)
		_, _ = w.Write([]byte(`{"malformed": `))
		return true
	case "hang":
		ms := f.HangMS
		if ms == 0 {
			ms = f.DelayMS
		}
		if ms == 0 {
			ms = 30000
		}
		if !sleepContext(r.Context(), time.Duration(ms)*time.Millisecond) {
			return true
		}
		if f.Status > 0 {
			body := f.Body
			if body == "" {
				body = `{"error":{"message":"mock fault: request hung then returned status"}}`
			}
			w.Header().Set("Content-Type", "application/json")
			w.WriteHeader(f.Status)
			_, _ = w.Write([]byte(body))
			return true
		}
		w.aborted = true
		panic(http.ErrAbortHandler)
	case "disconnect":
		if f.DelayMS > 0 && !sleepContext(r.Context(), time.Duration(f.DelayMS)*time.Millisecond) {
			return true
		}
		w.aborted = true
		panic(http.ErrAbortHandler)
	case "truncate":
		status := f.Status
		if status == 0 {
			status = http.StatusOK
		}
		body := f.Body
		if body == "" {
			body = `{"error":{"message":"this body will be truncated mid-stream","padding":"0123456789abcdef"}}`
		}
		cut := f.Truncate
		if cut <= 0 || cut >= len(body) {
			cut = len(body) / 2
			if cut < 1 {
				cut = 1
			}
			if cut >= len(body) {
				cut = len(body) - 1
			}
		}
		ct := f.ContentType
		if ct == "" {
			ct = "application/json"
		}
		w.Header().Set("Content-Type", ct)
		w.Header().Set("Content-Length", fmt.Sprintf("%d", len(body)))
		w.WriteHeader(status)
		_, _ = w.Write([]byte(body[:cut]))
		_ = http.NewResponseController(w).Flush()
		w.aborted = true
		panic(http.ErrAbortHandler)
	default:
		return false
	}
}

func addFaultHeaders(w http.ResponseWriter, f *Fault) {
	for k, v := range f.Headers {
		w.Header().Set(k, v)
	}
	if f.ID != "" {
		w.Header().Set("X-Mock-Fault", f.ID)
	}
}

func sleepContext(ctx context.Context, d time.Duration) bool {
	if d <= 0 {
		return true
	}
	timer := time.NewTimer(d)
	defer timer.Stop()
	select {
	case <-ctx.Done():
		return false
	case <-timer.C:
		return true
	}
}

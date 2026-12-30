package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/json"
	"fmt"
	"io"
	"log"
	"net/http"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode"
	"unicode/utf8"
)

const maxMockBodyBytes = 128 << 20

// Config 是进程启动参数。
type Config struct {
	ASRPolls   int
	LLMContent string
	Verbose    bool
}

// RuntimeConfig 可在运行中通过 /__admin/config 调整。
type RuntimeConfig struct {
	ASRPolls   int    `json:"asr_polls"`
	LLMContent string `json:"llm_content,omitempty"`

	// 后台客户端接口（版本检查 / 更新下载 / 心跳 / 问题上报）与生图接口的运行配置。
	UpdateVersion        string `json:"update_version,omitempty"`
	UpdateNotes          string `json:"update_notes,omitempty"`
	UpdatePackage        string `json:"update_package,omitempty"`
	UpdateSha256Override string `json:"update_sha256,omitempty"`
	UpdateResponse       string `json:"update_response,omitempty"`
	UpdateStatus         int    `json:"update_status,omitempty"`
	ReportStatus         int    `json:"report_status,omitempty"`
	ReportBody           string `json:"report_body,omitempty"`
	HeartbeatStatus      int    `json:"heartbeat_status,omitempty"`
	ImageB64             string `json:"image_b64,omitempty"`

	// 剪映小助手 / 素材服务（经本地 TLS MITM 代理拦截固定域名）的运行配置。
	MockFiles           map[string]string `json:"mock_files,omitempty"`
	CapcutGetDraftFiles []string          `json:"capcut_get_draft_files,omitempty"`
	CapcutVideoMode     string            `json:"capcut_video_mode,omitempty"`
	CapcutVideoProgress int               `json:"capcut_video_progress,omitempty"`
	CapcutVideoError    string            `json:"capcut_video_error,omitempty"`
	CapcutFailDrafts    []string          `json:"capcut_fail_drafts,omitempty"`
	MockFileDelayMS     int               `json:"mock_file_delay_ms,omitempty"`
}

// RequestRecord 是账本中的一条请求记录（不保存密钥与完整请求体）。
type RequestRecord struct {
	Seq         int64  `json:"seq"`
	Time        string `json:"time"`
	Method      string `json:"method"`
	Host        string `json:"host"`
	Path        string `json:"path"`
	Query       string `json:"query,omitempty"`
	Remote      string `json:"remote,omitempty"`
	Status      int    `json:"status"`
	Bytes       int    `json:"bytes"`
	DurationMs  int64  `json:"duration_ms"`
	Fault       string `json:"fault,omitempty"`
	Unmatched   bool   `json:"unmatched,omitempty"`
	Aborted     bool   `json:"aborted,omitempty"`
	BodyBytes   int    `json:"body_bytes,omitempty"`
	BodySHA256  string `json:"body_sha256,omitempty"`
	BodyPreview string `json:"body_preview,omitempty"`
	// JSON 请求体原文（上限 512KB），用于测试断言心跳/上报/更新请求的内容。
	BodyText    string `json:"body,omitempty"`
	AuthPresent bool   `json:"auth_present,omitempty"`
}

type RouteCount struct {
	Method string `json:"method"`
	Path   string `json:"path"`
	Count  int    `json:"count"`
}

type Stats struct {
	TotalRequests     int          `json:"total_requests"`
	UnmatchedRequests int          `json:"unmatched_requests"`
	FaultedRequests   int          `json:"faulted_requests"`
	AbortedRequests   int          `json:"aborted_requests"`
	TotalBodyBytes    int64        `json:"total_body_bytes"`
	Counts            []RouteCount `json:"counts"`
	Hosts             []string     `json:"hosts"`

	// 跨 /__admin/reset 累计的终身统计：防止测试在 reset 之间漏掉未匹配路由请求。
	LifetimeRequests   int          `json:"lifetime_requests"`
	LifetimeUnmatched  int          `json:"lifetime_unmatched"`
	LifetimeFaulted    int          `json:"lifetime_faulted"`
	LifetimeAborted    int          `json:"lifetime_aborted"`
	LifetimeTotalBytes int64        `json:"lifetime_total_body_bytes"`
	LifetimeCounts     []RouteCount `json:"lifetime_counts"`
	LifetimeHosts      []string     `json:"lifetime_hosts"`
}

type asrTask struct {
	ID        string
	Polls     int
	CreatedAt time.Time
}

// Server 实现 http.Handler，同时提供管理接口。
type Server struct {
	cfg Config

	mu       sync.Mutex
	runtime  RuntimeConfig
	ledger   []RequestRecord
	faults   []*Fault
	seq      int64
	counters map[string]int64
	asrTasks map[string]*asrTask

	lifetimeRequests  int
	lifetimeUnmatched int
	lifetimeFaulted   int
	lifetimeAborted   int
	lifetimeBodyBytes int64
	lifetimeCounts    map[string]int64
	lifetimeHosts     map[string]struct{}

	// HTTP mock 自身的回环监听地址，用于给代理请求生成回环 Host 与文件 URL。
	listenAddr string
}

func (s *Server) setListenAddr(addr string) {
	s.listenAddr = addr
}

func NewServer(cfg Config) *Server {
	s := &Server{
		cfg:            cfg,
		lifetimeCounts: map[string]int64{},
		lifetimeHosts:  map[string]struct{}{},
	}
	s.runtime = RuntimeConfig{ASRPolls: cfg.ASRPolls, LLMContent: cfg.LLMContent}
	s.resetStateLocked()
	return s
}

func (s *Server) resetStateLocked() {
	s.ledger = nil
	s.faults = nil
	s.seq = 0
	s.counters = map[string]int64{}
	s.asrTasks = map[string]*asrTask{}
}

func (s *Server) nextIDLocked(prefix string) string {
	s.counters[prefix]++
	return fmt.Sprintf("%s-%04d", prefix, s.counters[prefix])
}

func (s *Server) runtimeSnapshot() RuntimeConfig {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.runtime
}

// statusRecorder 捕获状态码、响应字节数，并透传 Flush/Unwrap。
type statusRecorder struct {
	http.ResponseWriter
	status  int
	bytes   int
	aborted bool
}

func (r *statusRecorder) WriteHeader(code int) {
	if r.status != 0 {
		return
	}
	r.status = code
	r.ResponseWriter.WriteHeader(code)
}

func (r *statusRecorder) Write(p []byte) (int, error) {
	if r.status == 0 {
		r.WriteHeader(http.StatusOK)
	}
	n, err := r.ResponseWriter.Write(p)
	r.bytes += n
	return n, err
}

func (r *statusRecorder) Unwrap() http.ResponseWriter {
	return r.ResponseWriter
}

func (s *Server) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	path := r.URL.Path
	switch {
	case path == "/health":
		writeJSON(w, http.StatusOK, map[string]any{
			"status":  "ok",
			"service": "mock-service-plane",
		})
		return
	case strings.HasPrefix(path, "/__admin/"):
		s.handleAdmin(w, r)
		return
	}
	s.handleBusiness(w, r)
}

func (s *Server) handleBusiness(w http.ResponseWriter, r *http.Request) {
	start := time.Now()
	sw := &statusRecorder{ResponseWriter: w}

	rec := RequestRecord{
		Time:        start.UTC().Format(time.RFC3339Nano),
		Method:      r.Method,
		Host:        r.Host,
		Path:        r.URL.Path,
		Query:       r.URL.RawQuery,
		Remote:      r.RemoteAddr,
		AuthPresent: r.Header.Get("Authorization") != "" || r.Header.Get("X-Api-Key") != "",
	}

	defer func() {
		p := recover()
		if sw.status == 0 && !sw.aborted && p == nil {
			sw.status = http.StatusOK
		}
		rec.Status = sw.status
		rec.Bytes = sw.bytes
		rec.Aborted = sw.aborted
		rec.DurationMs = time.Since(start).Milliseconds()
		s.recordRequest(rec)
		if s.cfg.Verbose {
			log.Printf("%s %s%s -> status=%d bytes=%d %dms fault=%q aborted=%v",
				rec.Method, rec.Path, querySuffix(rec.Query), rec.Status, rec.Bytes,
				rec.DurationMs, rec.Fault, rec.Aborted)
		}
		if p != nil {
			if p != http.ErrAbortHandler {
				log.Printf("panic in mock handler %s %s: %v", r.Method, r.URL.Path, p)
			}
			panic(p)
		}
	}()

	body, tooLarge, err := readBodyLimited(r)
	if err != nil {
		writeJSON(sw, http.StatusBadRequest, map[string]any{
			"error": map[string]any{"message": "读取请求体失败: " + err.Error()},
		})
		return
	}
	if tooLarge {
		writeJSON(sw, http.StatusRequestEntityTooLarge, map[string]any{
			"error": map[string]any{"message": "请求体超过 mock 上限"},
		})
		return
	}
	rec.BodyBytes = len(body)
	if len(body) > 0 {
		sum := sha256.Sum256(body)
		rec.BodySHA256 = fmt.Sprintf("%x", sum[:])
		rec.BodyPreview = makePreview(body, 240)
		contentType := strings.ToLower(r.Header.Get("Content-Type"))
		if strings.Contains(contentType, "json") && len(body) <= 512<<10 {
			rec.BodyText = string(body)
		}
	}

	if fault := s.matchFault(r.Method, r.URL.Path); fault != nil {
		rec.Fault = fault.ID
		if s.applyFault(sw, r, fault) {
			return
		}
	}

	if !s.route(sw, r, body, &rec) {
		rec.Unmatched = true
		writeJSON(sw, http.StatusNotFound, map[string]any{
			"error": map[string]any{
				"message": fmt.Sprintf("mock-service-plane: no route for %s %s", r.Method, r.URL.Path),
			},
		})
	}
}

func querySuffix(q string) string {
	if q == "" {
		return ""
	}
	return "?" + q
}

func (s *Server) route(sw *statusRecorder, r *http.Request, body []byte, rec *RequestRecord) bool {
	path := r.URL.Path
	method := r.Method

	switch {
	case path == "/v1/models":
		if method != http.MethodGet {
			return methodNotAllowed(sw, rec, http.MethodGet)
		}
		s.handleModels(sw, r)
		return true
	case path == "/v1/audio/transcriptions/tasks":
		if method != http.MethodPost {
			return methodNotAllowed(sw, rec, http.MethodPost)
		}
		s.handleASRTaskSubmit(sw, r)
		return true
	case strings.HasPrefix(path, "/v1/audio/transcriptions/tasks/"):
		if method != http.MethodGet {
			return methodNotAllowed(sw, rec, http.MethodGet)
		}
		s.handleASRTaskPoll(sw, r, strings.TrimPrefix(path, "/v1/audio/transcriptions/tasks/"))
		return true
	case path == "/v1/audio/transcriptions":
		if method != http.MethodPost {
			return methodNotAllowed(sw, rec, http.MethodPost)
		}
		s.handleASRTranscribe(sw, r)
		return true
	case path == "/v1/chat/completions":
		if method != http.MethodPost {
			return methodNotAllowed(sw, rec, http.MethodPost)
		}
		s.handleChatCompletions(sw, r, body)
		return true
	case path == "/v1/images/generations":
		if method != http.MethodPost {
			return methodNotAllowed(sw, rec, http.MethodPost)
		}
		s.handleImageGenerations(sw, r)
		return true
	case path == "/openapi/webui/v1/client-versions/latest":
		if method != http.MethodGet {
			return methodNotAllowed(sw, rec, http.MethodGet)
		}
		s.handleLatestVersion(sw, r)
		return true
	case path == "/openapi/webui/v1/clients/heartbeat":
		if method != http.MethodPost {
			return methodNotAllowed(sw, rec, http.MethodPost)
		}
		s.handleHeartbeat(sw, r)
		return true
	case path == "/openapi/webui/v1/client-reports":
		if method != http.MethodPost {
			return methodNotAllowed(sw, rec, http.MethodPost)
		}
		s.handleClientReport(sw, r)
		return true
	case strings.HasPrefix(path, "/downloads/"):
		if method != http.MethodGet {
			return methodNotAllowed(sw, rec, http.MethodGet)
		}
		s.handleDownload(sw, r)
		return true
	case strings.HasPrefix(path, "/openapi/capcut-mate/v1/"):
		s.handleCapCutMate(sw, r, method, body)
		return true
	case strings.HasPrefix(path, "/openapi/assets/v1/"):
		if method != http.MethodGet {
			return methodNotAllowed(sw, rec, http.MethodGet)
		}
		s.handleAssets(sw, r)
		return true
	case strings.HasPrefix(path, "/mockfiles/"):
		if method != http.MethodGet && method != http.MethodHead {
			return methodNotAllowed(sw, rec, http.MethodGet)
		}
		s.handleMockFile(sw, r)
		return true
	}
	return false
}

func methodNotAllowed(sw *statusRecorder, rec *RequestRecord, want string) bool {
	if rec != nil {
		rec.Unmatched = true
	}
	sw.Header().Set("Allow", want)
	writeJSON(sw, http.StatusMethodNotAllowed, map[string]any{
		"error": map[string]any{"message": "method not allowed; want " + want},
	})
	return true
}

func (s *Server) recordRequest(rec RequestRecord) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.seq++
	rec.Seq = s.seq
	if len(s.ledger) < 200000 {
		s.ledger = append(s.ledger, rec)
	}
	s.lifetimeRequests++
	s.lifetimeBodyBytes += int64(rec.BodyBytes)
	if rec.Unmatched {
		s.lifetimeUnmatched++
	}
	if rec.Fault != "" {
		s.lifetimeFaulted++
	}
	if rec.Aborted {
		s.lifetimeAborted++
	}
	s.lifetimeCounts[rec.Method+" "+rec.Path]++
	if rec.Host != "" {
		s.lifetimeHosts[rec.Host] = struct{}{}
	}
}

// ---------- admin ----------

func (s *Server) handleAdmin(w http.ResponseWriter, r *http.Request) {
	path := r.URL.Path
	switch {
	case path == "/__admin/requests" && r.Method == http.MethodGet:
		since, _ := strconv.ParseInt(r.URL.Query().Get("since"), 10, 64)
		s.mu.Lock()
		total := len(s.ledger)
		filtered := make([]RequestRecord, 0, total)
		for _, rec := range s.ledger {
			if rec.Seq > since {
				filtered = append(filtered, rec)
			}
		}
		s.mu.Unlock()
		writeJSON(w, http.StatusOK, map[string]any{"total": total, "requests": filtered})
	case path == "/__admin/stats" && r.Method == http.MethodGet:
		writeJSON(w, http.StatusOK, s.stats())
	case path == "/__admin/reset" && r.Method == http.MethodPost:
		s.mu.Lock()
		// 保留 RuntimeConfig（含 asr_polls / llm_content），只清空账本、故障和任务状态。
		s.resetStateLocked()
		s.mu.Unlock()
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	case path == "/__admin/faults":
		s.handleAdminFaults(w, r)
	case strings.HasPrefix(path, "/__admin/faults/") && r.Method == http.MethodDelete:
		id := strings.TrimPrefix(path, "/__admin/faults/")
		s.mu.Lock()
		kept := s.faults[:0]
		removed := false
		for _, f := range s.faults {
			if f.ID == id {
				removed = true
				continue
			}
			kept = append(kept, f)
		}
		s.faults = kept
		s.mu.Unlock()
		if !removed {
			writeJSON(w, http.StatusNotFound, map[string]any{"ok": false, "error": "fault not found"})
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	case path == "/__admin/config":
		s.handleAdminConfig(w, r)
	case path == "/__admin/assert" && r.Method == http.MethodPost:
		s.handleAdminAssert(w, r)
	default:
		writeJSON(w, http.StatusNotFound, map[string]any{
			"error": map[string]any{"message": "unknown admin endpoint: " + path},
		})
	}
}

func (s *Server) stats() Stats {
	s.mu.Lock()
	defer s.mu.Unlock()
	stats := Stats{TotalRequests: len(s.ledger)}
	type key struct{ method, path string }
	counts := map[key]int{}
	hosts := map[string]struct{}{}
	for _, rec := range s.ledger {
		if rec.Unmatched {
			stats.UnmatchedRequests++
		}
		if rec.Fault != "" {
			stats.FaultedRequests++
		}
		if rec.Aborted {
			stats.AbortedRequests++
		}
		stats.TotalBodyBytes += int64(rec.BodyBytes)
		counts[key{rec.Method, rec.Path}]++
		if rec.Host != "" {
			hosts[rec.Host] = struct{}{}
		}
	}
	for k, n := range counts {
		stats.Counts = append(stats.Counts, RouteCount{Method: k.method, Path: k.path, Count: n})
	}
	sort.Slice(stats.Counts, func(i, j int) bool {
		if stats.Counts[i].Path == stats.Counts[j].Path {
			return stats.Counts[i].Method < stats.Counts[j].Method
		}
		return stats.Counts[i].Path < stats.Counts[j].Path
	})
	for h := range hosts {
		stats.Hosts = append(stats.Hosts, h)
	}
	sort.Strings(stats.Hosts)

	stats.LifetimeRequests = s.lifetimeRequests
	stats.LifetimeUnmatched = s.lifetimeUnmatched
	stats.LifetimeFaulted = s.lifetimeFaulted
	stats.LifetimeAborted = s.lifetimeAborted
	stats.LifetimeTotalBytes = s.lifetimeBodyBytes
	for key, n := range s.lifetimeCounts {
		parts := strings.SplitN(key, " ", 2)
		pathPart := ""
		if len(parts) == 2 {
			pathPart = parts[1]
		}
		stats.LifetimeCounts = append(stats.LifetimeCounts, RouteCount{
			Method: parts[0], Path: pathPart, Count: int(n),
		})
	}
	sort.Slice(stats.LifetimeCounts, func(i, j int) bool {
		if stats.LifetimeCounts[i].Path == stats.LifetimeCounts[j].Path {
			return stats.LifetimeCounts[i].Method < stats.LifetimeCounts[j].Method
		}
		return stats.LifetimeCounts[i].Path < stats.LifetimeCounts[j].Path
	})
	for h := range s.lifetimeHosts {
		stats.LifetimeHosts = append(stats.LifetimeHosts, h)
	}
	sort.Strings(stats.LifetimeHosts)
	return stats
}

func (s *Server) handleAdminFaults(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		s.mu.Lock()
		list := make([]Fault, 0, len(s.faults))
		for _, f := range s.faults {
			list = append(list, *f)
		}
		s.mu.Unlock()
		writeJSON(w, http.StatusOK, map[string]any{"faults": list})
	case http.MethodPost:
		body, err := io.ReadAll(io.LimitReader(r.Body, 4<<20))
		if err != nil {
			writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error()})
			return
		}
		list, err := parseFaultInput(body)
		if err != nil {
			writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error()})
			return
		}
		if err := s.SetFaults(list); err != nil {
			writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error()})
			return
		}
		s.mu.Lock()
		out := make([]Fault, 0, len(s.faults))
		for _, f := range s.faults {
			out = append(out, *f)
		}
		s.mu.Unlock()
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "faults": out})
	case http.MethodDelete:
		s.mu.Lock()
		s.faults = nil
		s.mu.Unlock()
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	default:
		writeJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
	}
}

func parseFaultInput(body []byte) ([]Fault, error) {
	trimmed := bytes.TrimSpace(body)
	if len(trimmed) == 0 {
		return nil, fmt.Errorf("empty body")
	}
	if trimmed[0] == '[' {
		var list []Fault
		if err := json.Unmarshal(trimmed, &list); err != nil {
			return nil, err
		}
		return list, nil
	}
	var f Fault
	if err := json.Unmarshal(trimmed, &f); err != nil {
		return nil, err
	}
	return []Fault{f}, nil
}

// SetFaults 校验并替换当前故障列表（相同 ID 覆盖旧规则）。
func (s *Server) SetFaults(list []Fault) error {
	prepared := make([]*Fault, 0, len(list))
	for i := range list {
		f := list[i]
		if f.ID == "" {
			f.ID = fmt.Sprintf("fault-%d", i+1)
		}
		f.Seen = 0
		f.Applied = 0
		if err := validateFault(&f); err != nil {
			return err
		}
		prepared = append(prepared, &f)
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, nf := range prepared {
		replaced := false
		for i, old := range s.faults {
			if old.ID == nf.ID {
				s.faults[i] = nf
				replaced = true
				break
			}
		}
		if !replaced {
			s.faults = append(s.faults, nf)
		}
	}
	return nil
}

func (s *Server) handleAdminConfig(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		writeJSON(w, http.StatusOK, s.runtimeSnapshot())
	case http.MethodPost:
		var patch struct {
			ASRPolls             *int               `json:"asr_polls"`
			LLMContent           *string            `json:"llm_content"`
			UpdateVersion        *string            `json:"update_version"`
			UpdateNotes          *string            `json:"update_notes"`
			UpdatePackage        *string            `json:"update_package"`
			UpdateSha256Override *string            `json:"update_sha256"`
			UpdateResponse       *string            `json:"update_response"`
			UpdateStatus         *int               `json:"update_status"`
			ReportStatus         *int               `json:"report_status"`
			ReportBody           *string            `json:"report_body"`
			HeartbeatStatus      *int               `json:"heartbeat_status"`
			ImageB64             *string            `json:"image_b64"`
			MockFiles            *map[string]string `json:"mock_files"`
			CapcutGetDraftFiles  *[]string          `json:"capcut_get_draft_files"`
			CapcutVideoMode      *string            `json:"capcut_video_mode"`
			CapcutVideoProgress  *int               `json:"capcut_video_progress"`
			CapcutVideoError     *string            `json:"capcut_video_error"`
			CapcutFailDrafts     *[]string          `json:"capcut_fail_drafts"`
			MockFileDelayMS      *int               `json:"mock_file_delay_ms"`
		}
		if err := json.NewDecoder(io.LimitReader(r.Body, 4<<20)).Decode(&patch); err != nil {
			writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error()})
			return
		}
		s.mu.Lock()
		if patch.ASRPolls != nil {
			s.runtime.ASRPolls = *patch.ASRPolls
		}
		if patch.LLMContent != nil {
			s.runtime.LLMContent = *patch.LLMContent
		}
		if patch.UpdateVersion != nil {
			s.runtime.UpdateVersion = *patch.UpdateVersion
		}
		if patch.UpdateNotes != nil {
			s.runtime.UpdateNotes = *patch.UpdateNotes
		}
		if patch.UpdatePackage != nil {
			s.runtime.UpdatePackage = *patch.UpdatePackage
		}
		if patch.UpdateSha256Override != nil {
			s.runtime.UpdateSha256Override = *patch.UpdateSha256Override
		}
		if patch.UpdateResponse != nil {
			s.runtime.UpdateResponse = *patch.UpdateResponse
		}
		if patch.UpdateStatus != nil {
			s.runtime.UpdateStatus = *patch.UpdateStatus
		}
		if patch.ReportStatus != nil {
			s.runtime.ReportStatus = *patch.ReportStatus
		}
		if patch.ReportBody != nil {
			s.runtime.ReportBody = *patch.ReportBody
		}
		if patch.HeartbeatStatus != nil {
			s.runtime.HeartbeatStatus = *patch.HeartbeatStatus
		}
		if patch.ImageB64 != nil {
			s.runtime.ImageB64 = *patch.ImageB64
		}
		if patch.MockFiles != nil {
			s.runtime.MockFiles = *patch.MockFiles
		}
		if patch.CapcutGetDraftFiles != nil {
			s.runtime.CapcutGetDraftFiles = *patch.CapcutGetDraftFiles
		}
		if patch.CapcutVideoMode != nil {
			s.runtime.CapcutVideoMode = *patch.CapcutVideoMode
		}
		if patch.CapcutVideoProgress != nil {
			s.runtime.CapcutVideoProgress = *patch.CapcutVideoProgress
		}
		if patch.CapcutVideoError != nil {
			s.runtime.CapcutVideoError = *patch.CapcutVideoError
		}
		if patch.CapcutFailDrafts != nil {
			s.runtime.CapcutFailDrafts = *patch.CapcutFailDrafts
		}
		if patch.MockFileDelayMS != nil {
			s.runtime.MockFileDelayMS = *patch.MockFileDelayMS
		}
		snap := s.runtime
		s.mu.Unlock()
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "config": snap})
	default:
		writeJSON(w, http.StatusMethodNotAllowed, map[string]any{"error": "method not allowed"})
	}
}

type expectRule struct {
	Method string `json:"method"`
	Path   string `json:"path"`
	Host   string `json:"host,omitempty"`
	Count  *int   `json:"count,omitempty"`
	Min    *int   `json:"min,omitempty"`
	Max    *int   `json:"max,omitempty"`
}

type assertRequest struct {
	Expect          []expectRule `json:"expect"`
	ForbidUnmatched *bool        `json:"forbid_unmatched,omitempty"`
}

func (s *Server) handleAdminAssert(w http.ResponseWriter, r *http.Request) {
	var req assertRequest
	if err := json.NewDecoder(io.LimitReader(r.Body, 4<<20)).Decode(&req); err != nil {
		writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error()})
		return
	}
	forbidUnmatched := true
	if req.ForbidUnmatched != nil {
		forbidUnmatched = *req.ForbidUnmatched
	}

	s.mu.Lock()
	ledger := append([]RequestRecord(nil), s.ledger...)
	s.mu.Unlock()

	mismatches := []string{}
	for i, rule := range req.Expect {
		got := 0
		for _, rec := range ledger {
			if rule.Method != "" && rule.Method != "*" && !strings.EqualFold(rule.Method, rec.Method) {
				continue
			}
			if !matchPattern(rule.Path, rec.Path) {
				continue
			}
			if rule.Host != "" && !matchPattern(rule.Host, rec.Host) {
				continue
			}
			got++
		}
		label := fmt.Sprintf("expect[%d] %s %s", i, defaultStr(rule.Method, "*"), rule.Path)
		if rule.Count != nil && got != *rule.Count {
			mismatches = append(mismatches, fmt.Sprintf("%s: got %d, want exactly %d", label, got, *rule.Count))
		}
		if rule.Min != nil && got < *rule.Min {
			mismatches = append(mismatches, fmt.Sprintf("%s: got %d, want >= %d", label, got, *rule.Min))
		}
		if rule.Max != nil && got > *rule.Max {
			mismatches = append(mismatches, fmt.Sprintf("%s: got %d, want <= %d", label, got, *rule.Max))
		}
	}
	if forbidUnmatched {
		for _, rec := range ledger {
			if rec.Unmatched {
				mismatches = append(mismatches, fmt.Sprintf("unmatched request: %s %s", rec.Method, rec.Path))
			}
		}
	}

	result := map[string]any{"ok": len(mismatches) == 0, "mismatches": mismatches}
	status := http.StatusOK
	if len(mismatches) > 0 {
		status = http.StatusConflict
	}
	writeJSON(w, status, result)
}

func defaultStr(v, fallback string) string {
	if strings.TrimSpace(v) == "" {
		return fallback
	}
	return v
}

// ---------- helpers ----------

func readBodyLimited(r *http.Request) ([]byte, bool, error) {
	if r.Body == nil {
		return nil, false, nil
	}
	data, err := io.ReadAll(io.LimitReader(r.Body, maxMockBodyBytes+1))
	if err != nil {
		return nil, false, err
	}
	tooLarge := len(data) > maxMockBodyBytes
	if tooLarge {
		data = data[:maxMockBodyBytes]
	}
	r.Body = io.NopCloser(bytes.NewReader(data))
	return data, tooLarge, nil
}

func makePreview(body []byte, limit int) string {
	if len(body) == 0 {
		return ""
	}
	truncated := false
	if len(body) > limit {
		body = body[:limit]
		truncated = true
	}
	if !utf8.Valid(body) {
		return fmt.Sprintf("<binary %d bytes>", len(body))
	}
	var b strings.Builder
	count := 0
	for _, r := range string(body) {
		if count >= limit {
			truncated = true
			break
		}
		if unicode.IsPrint(r) || r == '\n' || r == '\t' {
			b.WriteRune(r)
		} else {
			b.WriteRune('.')
		}
		count++
	}
	if truncated {
		b.WriteString("…")
	}
	return b.String()
}

func writeJSON(w http.ResponseWriter, status int, payload any) {
	data, err := json.Marshal(payload)
	if err != nil {
		http.Error(w, `{"error":{"message":"mock: json marshal failed"}}`, http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	_, _ = w.Write(data)
}

func gatewayError(w http.ResponseWriter, status int, message string) {
	writeJSON(w, status, map[string]any{
		"error": map[string]any{"message": message, "type": "mock_service_error"},
	})
}

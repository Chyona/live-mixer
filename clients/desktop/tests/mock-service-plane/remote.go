package main

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/url"
	"strconv"
	"strings"
	"time"
)

// 剪映小助手 / 素材服务 / mock 文件下载路由。
// 固定域名请求由本地 TLS MITM 代理拦截后转发到这里，路径与真实服务一致。

func (s *Server) mockFileURL(key string) string {
	return "https://capcut-mate.jcaigc.cn/mockfiles/" + strings.TrimPrefix(key, "/")
}

func (s *Server) assetFileURL(key string) string {
	return "https://assets.gogoshine.com/mockfiles/" + strings.TrimPrefix(key, "/")
}

func draftIDFromDraftURL(raw string) string {
	parsed, err := url.Parse(strings.TrimSpace(raw))
	if err != nil {
		return "unknown"
	}
	id := parsed.Query().Get("draft_id")
	if id == "" {
		return "unknown"
	}
	return id
}

func (s *Server) draftShouldFail(rt RuntimeConfig, draftID string) bool {
	for _, item := range rt.CapcutFailDrafts {
		if item == draftID {
			return true
		}
	}
	return false
}

func (s *Server) writeMockDraftFailure(w http.ResponseWriter) {
	writeJSON(w, http.StatusOK, map[string]any{
		"code": 5001, "message": "mock draft failure",
	})
}

func (s *Server) handleCapCutMate(w *statusRecorder, r *http.Request, method string, body []byte) {
	if method != http.MethodGet && method != http.MethodPost {
		w.Header().Set("Allow", "GET, POST")
		writeJSON(w, http.StatusMethodNotAllowed, map[string]any{
			"code": 405, "message": "method not allowed",
		})
		return
	}
	rt := s.runtimeSnapshot()
	endpoint := strings.TrimPrefix(r.URL.Path, "/openapi/capcut-mate/v1/")
	ok := func(fields map[string]any) {
		payload := map[string]any{"code": 0}
		for k, v := range fields {
			payload[k] = v
		}
		writeJSON(w, http.StatusOK, payload)
	}
	switch endpoint {
	case "upload_file":
		ok(map[string]any{"url": s.mockFileURL("uploaded.bin")})
	case "create_draft":
		s.mu.Lock()
		id := s.nextIDLocked("mock-draft")
		s.mu.Unlock()
		ok(map[string]any{
			"draft_url": "https://capcut-mate.jcaigc.cn/draft/detail?draft_id=" + id,
		})
	case "gen_video":
		var payload struct {
			DraftURL string `json:"draft_url"`
		}
		_ = json.Unmarshal(body, &payload)
		if s.draftShouldFail(rt, draftIDFromDraftURL(payload.DraftURL)) {
			s.writeMockDraftFailure(w)
			return
		}
		ok(map[string]any{})
	case "gen_video_status":
		var payload struct {
			DraftURL string `json:"draft_url"`
		}
		_ = json.Unmarshal(body, &payload)
		draftID := draftIDFromDraftURL(payload.DraftURL)
		if s.draftShouldFail(rt, draftID) {
			s.writeMockDraftFailure(w)
			return
		}
		mode := strings.ToLower(strings.TrimSpace(rt.CapcutVideoMode))
		if mode == "" {
			mode = "completed"
		}
		progress := rt.CapcutVideoProgress
		switch mode {
		case "processing", "pending":
			if progress == 0 {
				progress = 30
			}
			ok(map[string]any{"status": mode, "progress": progress})
		case "failed":
			if progress == 0 {
				progress = 10
			}
			message := rt.CapcutVideoError
			if message == "" {
				message = "mock render failed"
			}
			ok(map[string]any{
				"status": "failed", "progress": progress, "error_message": message,
			})
		case "unknown":
			ok(map[string]any{"status": "mystery", "progress": 50})
		default:
			if progress == 0 {
				progress = 100
			}
			ok(map[string]any{
				"status":    "completed",
				"progress":  progress,
				"video_url": s.mockFileURL("exports/" + draftID + ".mp4"),
			})
		}
	case "get_draft":
		if s.draftShouldFail(rt, strings.TrimSpace(r.URL.Query().Get("draft_id"))) {
			s.writeMockDraftFailure(w)
			return
		}
		files := make([]string, 0, len(rt.CapcutGetDraftFiles))
		for _, item := range rt.CapcutGetDraftFiles {
			files = append(files, s.mockFileURL(item))
		}
		ok(map[string]any{"files": files})
	case "add_videos", "add_images", "add_sticker", "add_captions",
		"add_effects", "add_filters", "add_audios", "add_keyframes", "add_masks":
		ok(map[string]any{})
	default:
		writeJSON(w, http.StatusOK, map[string]any{
			"code": 404, "message": "mock capcut-mate: unknown endpoint " + endpoint,
		})
	}
}

func (s *Server) handleAssets(w *statusRecorder, r *http.Request) {
	endpoint := strings.TrimPrefix(r.URL.Path, "/openapi/assets/v1/")
	ok := func(data any) {
		writeJSON(w, http.StatusOK, map[string]any{"code": 0, "data": data})
	}
	switch {
	case endpoint == "bgm/random":
		ok(map[string]any{"items": []map[string]any{
			{
				"resource_id": "bgm-mock-1",
				"name":        "Mock 背景音乐",
				"file_url":    s.assetFileURL("assets/bgm-mock-1.mp3"),
				"duration_ms": 120000,
			},
		}})
	case endpoint == "images/random":
		ok(map[string]any{"items": []map[string]any{
			{
				"resource_id": "img-mock-1",
				"file_url":    s.assetFileURL("assets/img-mock-1.png"),
				"width":       1080,
				"height":      1920,
			},
			{
				"resource_id": 42,
				"file_url":    s.assetFileURL("assets/img-mock-2.png"),
				"width":       720,
				"height":      1280,
			},
			{"resource_id": "img-invalid"},
		}})
	case endpoint == "sfx":
		ok(map[string]any{"items": []map[string]any{
			{
				"resource_id": "sfx-mock-1",
				"name":        "Mock 音效一",
				"file_url":    s.assetFileURL("assets/sfx-mock-1.mp3"),
				"duration_ms": 800,
			},
			{
				"resource_id": "sfx-mock-2",
				"name":        "Mock 音效二",
				"file_url":    s.assetFileURL("assets/sfx-mock-2.mp3"),
				"duration_ms": 1500,
			},
			{
				"resource_id": "sfx-invalid-duration",
				"name":        "坏数据",
				"file_url":    s.assetFileURL("assets/sfx-bad.mp3"),
				"duration_ms": 0,
			},
			{
				"name":        "缺少 ID",
				"file_url":    s.assetFileURL("assets/sfx-bad2.mp3"),
				"duration_ms": 900,
			},
		}})
	case strings.HasPrefix(endpoint, "resources/"):
		id := strings.TrimPrefix(endpoint, "resources/")
		if strings.TrimSpace(id) == "" || id == "missing-url" {
			ok(map[string]any{"resource_id": id, "file_url": ""})
			return
		}
		ok(map[string]any{
			"resource_id": id,
			"file_url":    s.assetFileURL("resources/" + id + ".mp3"),
		})
	default:
		writeJSON(w, http.StatusOK, map[string]any{
			"code": 404, "message": "mock assets: unknown endpoint " + endpoint,
		})
	}
}

func (s *Server) handleMockFile(w *statusRecorder, r *http.Request) {
	rt := s.runtimeSnapshot()
	key := strings.TrimPrefix(r.URL.Path, "/mockfiles/")
	content, exists := rt.MockFiles[key]
	if !exists {
		writeJSON(w, http.StatusNotFound, map[string]any{
			"error": map[string]any{"message": "mock file not found: " + key},
		})
		return
	}
	if rt.MockFileDelayMS > 0 {
		select {
		case <-r.Context().Done():
			w.aborted = true
			return
		case <-time.After(time.Duration(rt.MockFileDelayMS) * time.Millisecond):
		}
	}
	data := []byte(content)
	if strings.HasSuffix(strings.ToLower(key), ".json") {
		w.Header().Set("Content-Type", "application/json; charset=utf-8")
	} else {
		w.Header().Set("Content-Type", "application/octet-stream")
	}
	rangeHeader := strings.TrimSpace(r.Header.Get("Range"))
	if strings.HasPrefix(rangeHeader, "bytes=") && len(data) > 0 {
		w.Header().Set("Content-Range", fmt.Sprintf("bytes 0-0/%d", len(data)))
		w.Header().Set("Content-Length", "1")
		w.Header().Set("Accept-Ranges", "bytes")
		w.WriteHeader(http.StatusPartialContent)
		if r.Method != http.MethodHead {
			_, _ = w.Write(data[:1])
		}
		return
	}
	w.Header().Set("Content-Length", strconv.Itoa(len(data)))
	w.WriteHeader(http.StatusOK)
	if r.Method != http.MethodHead {
		_, _ = w.Write(data)
	}
}

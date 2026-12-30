package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"net/http"
	"net/url"
	"strings"
)

// 后台客户端接口、更新包下载与生图接口的 mock 实现。
// 与 gateway.go 中的推理网关路由一样，均只用于离线测试（仅监听回环地址）。

const defaultTinyPngBase64 = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="

const defaultUpdatePackage = "mock-update-package-v1\n"

func (s *Server) updatePackageBytes() []byte {
	rt := s.runtimeSnapshot()
	if rt.UpdatePackage != "" {
		return []byte(rt.UpdatePackage)
	}
	return []byte(defaultUpdatePackage)
}

func (s *Server) handleLatestVersion(w http.ResponseWriter, r *http.Request) {
	rt := s.runtimeSnapshot()
	if rt.UpdateStatus != 0 {
		body := rt.UpdateResponse
		if body == "" {
			body = fmt.Sprintf(`{"code":%d,"message":"mock update error"}`, rt.UpdateStatus)
		}
		w.Header().Set("Content-Type", "application/json; charset=utf-8")
		w.WriteHeader(rt.UpdateStatus)
		_, _ = w.Write([]byte(body))
		return
	}
	if rt.UpdateResponse != "" {
		w.Header().Set("Content-Type", "application/json; charset=utf-8")
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(rt.UpdateResponse))
		return
	}

	version := rt.UpdateVersion
	if version == "" {
		version = "0.0.0"
	}
	data := map[string]any{"version": version}
	if rt.UpdateNotes != "" {
		data["releaseNotes"] = rt.UpdateNotes
	}
	if rt.UpdateVersion != "" {
		pkg := s.updatePackageBytes()
		sum := sha256.Sum256(pkg)
		digest := hex.EncodeToString(sum[:])
		if rt.UpdateSha256Override != "" {
			digest = strings.ToLower(strings.TrimSpace(rt.UpdateSha256Override))
		}
		base := "http://" + r.Host
		assetPath := base + "/downloads/" + url.PathEscape(
			"LiveMixStudio-"+version+"-setup.dmg")
		data["macosAppleUrl"] = assetPath
		data["macosAppleSha256"] = digest
		data["macosIntelUrl"] = assetPath
		data["macosIntelSha256"] = digest
		data["windowsX64Url"] = assetPath
		data["windowsX64Sha256"] = digest
	}
	writeJSON(w, http.StatusOK, map[string]any{"code": 0, "data": data})
}

func (s *Server) handleDownload(w http.ResponseWriter, _ *http.Request) {
	pkg := s.updatePackageBytes()
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("Content-Length", fmt.Sprintf("%d", len(pkg)))
	w.WriteHeader(http.StatusOK)
	_, _ = w.Write(pkg)
}

func (s *Server) handleHeartbeat(w http.ResponseWriter, _ *http.Request) {
	rt := s.runtimeSnapshot()
	status := rt.HeartbeatStatus
	if status == 0 {
		status = http.StatusOK
	}
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	if status >= 200 && status < 300 {
		_, _ = w.Write([]byte(`{"code":0,"ok":true}`))
		return
	}
	_, _ = w.Write([]byte(fmt.Sprintf(`{"code":%d,"message":"mock heartbeat error"}`, status)))
}

func (s *Server) handleClientReport(w http.ResponseWriter, _ *http.Request) {
	rt := s.runtimeSnapshot()
	status := rt.ReportStatus
	if status == 0 {
		status = http.StatusOK
	}
	body := rt.ReportBody
	if body == "" {
		if status >= 200 && status < 300 {
			body = `{"code":0,"ok":true}`
		} else {
			body = fmt.Sprintf(`{"code":%d,"message":"mock report error"}`, status)
		}
	}
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	_, _ = w.Write([]byte(body))
}

func (s *Server) handleImageGenerations(w http.ResponseWriter, _ *http.Request) {
	rt := s.runtimeSnapshot()
	b64 := rt.ImageB64
	if b64 == "" {
		b64 = defaultTinyPngBase64
	}
	payload := map[string]any{
		"created": 1700000000,
		"data": []map[string]any{
			{"b64_json": b64},
		},
	}
	body, err := json.Marshal(payload)
	if err != nil {
		gatewayError(w, http.StatusInternalServerError, "mock image json failed")
		return
	}
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(http.StatusOK)
	_, _ = w.Write(body)
}

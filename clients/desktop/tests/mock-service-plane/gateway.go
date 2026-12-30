package main

import (
	"encoding/json"
	"fmt"
	"math"
	"net/http"
	"regexp"
	"strconv"
	"strings"
	"time"
)

// ---------- /v1/models ----------

func (s *Server) handleModels(w http.ResponseWriter, _ *http.Request) {
	writeJSON(w, http.StatusOK, map[string]any{
		"object": "list",
		"data": []map[string]any{
			{"id": "mock-chat", "object": "model", "owned_by": "mock-service-plane"},
			{"id": "qwen3.8-flash", "object": "model", "owned_by": "mock-service-plane"},
			{"id": "volc.seedasr.auc", "object": "model", "owned_by": "mock-service-plane"},
			{"id": "volc.bigasr.auc_turbo", "object": "model", "owned_by": "mock-service-plane"},
		},
	})
}

// ---------- ASR ----------

func (s *Server) handleASRTaskSubmit(w http.ResponseWriter, r *http.Request) {
	if err := r.ParseMultipartForm(16 << 20); err != nil {
		gatewayError(w, http.StatusBadRequest, "ASR 提交需要 multipart/form-data: "+err.Error())
		return
	}
	fileURL := strings.TrimSpace(r.FormValue("file_url"))
	model := strings.TrimSpace(r.FormValue("model"))
	s.mu.Lock()
	id := s.nextIDLocked("mock-asr")
	s.asrTasks[id] = &asrTask{ID: id, CreatedAt: time.Now()}
	s.mu.Unlock()
	writeJSON(w, http.StatusOK, map[string]any{
		"task_id":  id,
		"status":   "queued",
		"file_url": fileURL,
		"model":    model,
	})
}

func (s *Server) handleASRTaskPoll(w http.ResponseWriter, _ *http.Request, id string) {
	s.mu.Lock()
	task, ok := s.asrTasks[id]
	if ok {
		task.Polls++
	}
	var polls int
	if ok {
		polls = task.Polls
	}
	s.mu.Unlock()
	if !ok {
		gatewayError(w, http.StatusNotFound, "ASR task not found: "+id)
		return
	}

	rt := s.runtimeSnapshot()
	if polls <= rt.ASRPolls {
		progress := 30
		if polls > 1 {
			progress = 70
		}
		writeJSON(w, http.StatusOK, map[string]any{
			"task_id":  id,
			"status":   "processing",
			"progress": progress,
		})
		return
	}

	transcript := defaultVerboseTranscript()
	transcript["task_id"] = id
	writeJSON(w, http.StatusOK, transcript)
}

func (s *Server) handleASRTranscribe(w http.ResponseWriter, r *http.Request) {
	if strings.HasPrefix(r.Header.Get("Content-Type"), "multipart/") {
		if err := r.ParseMultipartForm(64 << 20); err != nil {
			gatewayError(w, http.StatusBadRequest, "multipart 解析失败: "+err.Error())
			return
		}
		model := r.FormValue("model")
		if model != "" && !isKnownASRModel(model) {
			gatewayError(w, http.StatusBadRequest, "mock ASR: 未模拟的模型 "+model)
			return
		}
	}
	writeJSON(w, http.StatusOK, defaultVerboseTranscript())
}

func isKnownASRModel(model string) bool {
	switch model {
	case "volc.seedasr.auc", "volc.bigasr.auc_turbo", "qwen3-asr-flash", "bigmodel":
		return true
	default:
		return false
	}
}

// defaultVerboseTranscript 生成与网关 verbose_json 一致的兜底转写结果。
func defaultVerboseTranscript() map[string]any {
	sentences := []string{
		"欢迎来到直播间，今天和大家聊聊家庭理财。",
		"第一点是先留出三到六个月的生活备用金。",
		"第二点是分散配置，不要把所有资金放在一个篮子里。",
		"最后提醒大家，投资有风险，决策前请独立判断。",
	}
	segments := make([]map[string]any, 0, len(sentences))
	wordsOut := make([]map[string]any, 0)
	var cursor float64
	textAll := strings.Builder{}
	for _, sentence := range sentences {
		runes := []rune(sentence)
		segStart := cursor
		words := make([]map[string]any, 0, len(runes))
		for _, ch := range runes {
			start := roundSeconds(cursor)
			end := roundSeconds(cursor + 0.18)
			words = append(words, map[string]any{
				"word":  string(ch),
				"start": start,
				"end":   end,
			})
			wordsOut = append(wordsOut, map[string]any{"word": string(ch), "start": start, "end": end})
			cursor += 0.18
		}
		segments = append(segments, map[string]any{
			"id":         len(segments),
			"text":       sentence,
			"start":      roundSeconds(segStart),
			"end":        roundSeconds(cursor),
			"confidence": 0.92,
			"speaker":    "speaker_1",
			"words":      words,
		})
		textAll.WriteString(sentence)
	}
	return map[string]any{
		"task":     "transcribe",
		"language": "zh",
		"duration": roundSeconds(cursor),
		"text":     textAll.String(),
		"segments": segments,
		"words":    wordsOut,
		"usage":    map[string]any{"type": "duration", "seconds": roundSeconds(cursor)},
	}
}

func roundSeconds(v float64) float64 {
	return math.Round(v*1000) / 1000
}

// ---------- Chat Completions ----------

type chatMessage struct {
	Role    string          `json:"role"`
	Content json.RawMessage `json:"content"`
}

type chatCompletionRequest struct {
	Model          string        `json:"model"`
	Messages       []chatMessage `json:"messages"`
	Stream         bool          `json:"stream"`
	EnableThinking *bool         `json:"enable_thinking"`
	MaxTokens      *int          `json:"max_tokens"`
}

const mockReasoningBudget = 16000

// mockReasoningMode 模拟思考模型耗尽输出预算的场景：
// 未传 max_tokens 或预算低于 mockReasoningBudget 时以 finish_reason=length
// 结束；给足显式预算后恢复正常返回。"" 表示正常模型。
func mockReasoningMode(req chatCompletionRequest) string {
	switch req.Model {
	case "mock-reasoning-always":
		return "always"
	case "mock-reasoning-empty":
		if req.MaxTokens == nil || *req.MaxTokens < mockReasoningBudget {
			return "empty"
		}
	case "mock-reasoning-partial":
		if req.MaxTokens == nil || *req.MaxTokens < mockReasoningBudget {
			return "partial"
		}
	}
	return ""
}

func contentText(raw json.RawMessage) string {
	if len(raw) == 0 {
		return ""
	}
	var text string
	if err := json.Unmarshal(raw, &text); err == nil {
		return text
	}
	var parts []struct {
		Type string `json:"type"`
		Text string `json:"text"`
	}
	if err := json.Unmarshal(raw, &parts); err == nil {
		var b strings.Builder
		for _, part := range parts {
			b.WriteString(part.Text)
		}
		return b.String()
	}
	return ""
}

var (
	reASRLine      = regexp.MustCompile(`(?m)^\[(\d+)\]`)
	reAllCount     = regexp.MustCompile(`全部\s*(\d+)\s*条`)
	reNumberedLine = regexp.MustCompile(`(?m)^\s*(\d+)[\.、:：)]`)
)

func (s *Server) chatContent(messages []chatMessage) string {
	rt := s.runtimeSnapshot()
	if override := strings.TrimSpace(rt.LLMContent); override != "" {
		return override
	}

	var sys, user strings.Builder
	for _, m := range messages {
		text := contentText(m.Content)
		if strings.EqualFold(m.Role, "system") {
			sys.WriteString(text)
			sys.WriteString("\n")
		} else {
			user.WriteString(text)
			user.WriteString("\n")
		}
	}
	all := sys.String() + "\n" + user.String()
	lower := strings.ToLower(all)

	// 1. 中英双语字幕翻译。
	if strings.Contains(lower, "translations") || strings.Contains(all, "英文译文") {
		count := extractTranslationCount(user.String())
		items := make([]map[string]any, 0, count)
		for i := 0; i < count; i++ {
			items = append(items, map[string]any{
				"index": i,
				"text":  fmt.Sprintf("Mock English subtitle %d", i+1),
			})
		}
		return mustJSON(map[string]any{"translations": items})
	}

	// 2. 直播切片 / 选片：按用户提示里的 ASR 行号挑选前几个句段。
	if strings.Contains(lower, "indices") || strings.Contains(all, "视频ASR") || strings.Contains(all, "选片") {
		indices := extractASRIndices(user.String())
		if len(indices) == 0 {
			indices = extractASRIndices(all)
		}
		if len(indices) == 0 {
			indices = []int{0}
		}
		if len(indices) > 3 {
			indices = indices[:3]
		}
		return mustJSON(map[string]any{
			"indices":     indices,
			"title":       "Mock 切片标题",
			"description": "离线测试生成的切片内容简介，用于验证稳定性与可靠性。",
			"topics":      []string{"离线测试", "Mock"},
		})
	}

	// 3. 数字人口播 AI 写稿。
	if strings.Contains(lower, "\"script\"") || strings.Contains(all, "口播稿") {
		return mustJSON(map[string]any{
			"script":      "大家好，欢迎来到今天的分享。这是一段用于离线测试的口播文案，请结合真实业务替换。",
			"title":       "Mock 口播",
			"description": "离线测试口播文案",
			"topics":      []string{"离线测试", "口播"},
		})
	}

	// 4. 智能口播封面提示词生成（期望纯文本提示词）。
	if strings.Contains(all, "封面") || strings.Contains(lower, "poster") || strings.Contains(lower, "cover") {
		return "简洁现代风格的知识分享封面海报，蓝色渐变背景，主体人物居中，醒目标题文字，干净无水印"
	}

	return mustJSON(map[string]any{"ok": true, "mock": true, "note": "default mock response"})
}

func extractASRIndices(text string) []int {
	matches := reASRLine.FindAllStringSubmatch(text, -1)
	out := make([]int, 0, len(matches))
	seen := map[int]bool{}
	for _, m := range matches {
		n, err := strconv.Atoi(m[1])
		if err != nil || seen[n] {
			continue
		}
		seen[n] = true
		out = append(out, n)
	}
	if len(out) > 1 {
		out = out[:min(len(out), 2)]
	}
	return out
}

func extractTranslationCount(text string) int {
	if m := reAllCount.FindStringSubmatch(text); len(m) == 2 {
		if n, err := strconv.Atoi(m[1]); err == nil && n > 0 {
			return min(n, 64)
		}
	}
	matches := reNumberedLine.FindAllStringSubmatch(text, -1)
	if len(matches) > 0 {
		return min(len(matches), 64)
	}
	return 1
}

func (s *Server) handleChatCompletions(w http.ResponseWriter, r *http.Request, body []byte) {
	var req chatCompletionRequest
	if err := json.Unmarshal(body, &req); err != nil {
		gatewayError(w, http.StatusBadRequest, "解析 chat/completions 请求失败: "+err.Error())
		return
	}
	if strings.TrimSpace(req.Model) == "" {
		req.Model = "mock-chat"
	}
	content := s.chatContent(req.Messages)
	created := time.Now().Unix()
	id := "chatcmpl-mock"
	mode := mockReasoningMode(req)
	reasoningOnly := mode == "empty" || mode == "always"
	truncatedPartial := mode == "partial"
	partialContent := ""
	if truncatedPartial {
		runes := []rune(content)
		partialContent = string(runes[:min(len(runes), 12)])
	}

	if !req.Stream {
		outContent := content
		finishReason := "stop"
		completionTokens := len([]rune(outContent))
		if reasoningOnly {
			outContent = ""
			finishReason = "length"
			completionTokens = 4000
		} else if truncatedPartial {
			outContent = partialContent
			finishReason = "length"
			completionTokens = 4000
		}
		writeJSON(w, http.StatusOK, map[string]any{
			"id":      id,
			"object":  "chat.completion",
			"created": created,
			"model":   req.Model,
			"choices": []map[string]any{
				{
					"index": 0,
					"message": map[string]any{
						"role":    "assistant",
						"content": outContent,
					},
					"finish_reason": finishReason,
				},
			},
			"usage": map[string]any{
				"prompt_tokens":     16,
				"completion_tokens": completionTokens,
				"total_tokens":      16 + completionTokens,
			},
		})
		return
	}

	w.Header().Set("Content-Type", "text/event-stream; charset=utf-8")
	w.Header().Set("Cache-Control", "no-cache")
	w.Header().Set("Connection", "keep-alive")
	w.WriteHeader(http.StatusOK)
	rc := http.NewResponseController(w)
	writeDelta := func(delta map[string]any, finish any, usage map[string]any) bool {
		chunk := map[string]any{
			"id":      id,
			"object":  "chat.completion.chunk",
			"created": created,
			"model":   req.Model,
			"choices": []map[string]any{
				{"index": 0, "delta": delta, "finish_reason": finish},
			},
		}
		if usage != nil {
			chunk["usage"] = usage
		}
		data, _ := json.Marshal(chunk)
		if _, err := fmt.Fprintf(w, "data: %s\n\n", data); err != nil {
			return false
		}
		_ = rc.Flush()
		return true
	}

	if (req.EnableThinking != nil && *req.EnableThinking) || mode != "" {
		for _, thought := range []string{
			"先整理用户请求与可用素材信息，",
			"再按约束生成结构化结果。",
		} {
			if !writeDelta(map[string]any{"reasoning_content": thought}, nil, nil) {
				return
			}
			if !sleepContext(r.Context(), 3*time.Millisecond) {
				return
			}
		}
	}
	if reasoningOnly || truncatedPartial {
		truncatedUsage := map[string]any{
			"prompt_tokens":     16,
			"completion_tokens": 4000,
			"total_tokens":      4016,
		}
		if truncatedPartial &&
			!writeDelta(map[string]any{"content": partialContent}, nil, nil) {
			return
		}
		if !writeDelta(map[string]any{}, "length", truncatedUsage) {
			return
		}
		_, _ = fmt.Fprint(w, "data: [DONE]\n\n")
		_ = rc.Flush()
		return
	}

	runes := []rune(content)
	const chunkSize = 10
	for start := 0; start < len(runes); start += chunkSize {
		end := min(start+chunkSize, len(runes))
		if !writeDelta(map[string]any{"content": string(runes[start:end])}, nil, nil) {
			return
		}
		if !sleepContext(r.Context(), 2*time.Millisecond) {
			return
		}
	}
	usage := map[string]any{
		"prompt_tokens":     16,
		"completion_tokens": len(runes),
		"total_tokens":      16 + len(runes),
	}
	if !writeDelta(map[string]any{}, "stop", usage) {
		return
	}
	_, _ = fmt.Fprint(w, "data: [DONE]\n\n")
	_ = rc.Flush()
}

func mustJSON(v any) string {
	data, err := json.Marshal(v)
	if err != nil {
		return "{}"
	}
	return string(data)
}

func min(a, b int) int {
	if a < b {
		return a
	}
	return b
}

#pragma once
#include <string>
#include <vector>

// Rust 核心返回的状态 JSON 的解析结果（字段与 core/src/engine.rs 的 InputState 对应）。
struct CandidateItem {
    std::wstring text;
    std::wstring pinyin;
    std::wstring annotation;
};

struct EngineState {
    bool chineseMode = true;
    bool handled = false;
    std::wstring rawInput;
    std::wstring preedit;
    int highlightedIndex = 0;
    int page = 0;
    int totalPages = 0;
    int totalCandidates = 0;
    bool hasCommitted = false;
    std::wstring committedText;
    std::vector<CandidateItem> candidates;
    std::vector<CandidateItem> associations;
};

// 解析核心返回的 UTF-8 JSON。成功返回 true。手写小解析器，无第三方依赖。
bool ParseEngineState(const char* utf8Json, EngineState& out);

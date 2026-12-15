#pragma once

#include <string>
#include <vector>

// Rust 核心返回的状态 JSON 的解析结果（字段与 core/src/engine.rs 的 InputState 对应，
// 均为 UTF-8 字符串，与 Windows 端 JsonState 的字段一一对应，仅编码不同）。
struct CandidateItem {
    std::string text;
    std::string pinyin;
    std::string annotation;
};

struct EngineState {
    bool chineseMode = true;
    bool handled = false;
    std::string rawInput;
    std::string preedit;
    int highlightedIndex = 0;
    int page = 0;
    int totalPages = 0;
    int totalCandidates = 0;
    bool hasCommitted = false;
    std::string committedText;
    std::vector<CandidateItem> candidates;
    std::vector<CandidateItem> associations;
};

// 解析核心返回的 UTF-8 JSON。成功返回 true。手写小解析器，无第三方依赖。
bool ParseEngineState(const char* utf8Json, EngineState& out);

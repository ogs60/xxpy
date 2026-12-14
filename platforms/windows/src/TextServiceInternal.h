#pragma once
// TextService 各翻译单元共享的内部辅助函数声明（定义见 TextServiceHelpers.cpp）。
#include "TextService.h"
#include <cstdint>
#include <string>
#include <vector>

extern const WCHAR kNotifyWndClass[];

void AppendJsonEscaped(std::string& out, const std::string& s);
std::string SerializeCandidatesJson(const std::vector<CandidateItem>& items);

bool StartsWithAsciiCaseInsensitive(const std::wstring& s, const wchar_t* prefix);
bool IsVSpecialInput(const std::wstring& raw);
bool IsUrlOrEmailRaw(const std::wstring& raw);
const wchar_t* ShuangpinName(uint32_t scheme);
const wchar_t* ShuangpinShortTag(uint32_t scheme);
std::wstring CandidateHeader(const EngineState& st, uint32_t shuangpinScheme);

bool KeyDown(int vk);
bool VkToChar(WPARAM wParam, WCHAR& ch);
bool IsShiftVk(WPARAM wParam);
bool IsModifierVk(WPARAM wParam);
bool IsShuangpinCycleHotkey(WPARAM wParam);

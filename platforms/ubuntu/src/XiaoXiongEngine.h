#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <fcitx-config/configuration.h>
#include <fcitx-config/option.h>
#include <fcitx-utils/trackableobject.h>
#include <fcitx/addonfactory.h>
#include <fcitx/inputmethodengine.h>

#include "CandidateWindow.h"
#include "JsonState.h"

extern "C" {
#include "xiaoxiong.h"
}

namespace fcitx {
class InputContext;
class KeyEvent;
}

namespace fcitx {
// Fcitx5 配置项（对应 ~/.config/fcitx5/conf/xiaoxiong.conf）：
// - PageSize：每页候选数 1..9（与 macOS/Windows 菜单的 5/6/7/8/9 同范围）；
// - ShuangpinScheme：0=全拼，1=小熊双拼（搜狗键位）；
// - FuzzyFlags：模糊音位掩码，默认 0xFF 与核心默认（bit0..bit7 开）一致。
FCITX_CONFIGURATION(
    XiaoXiongConfig,
    Option<int, IntConstrain> pageSize{this, "PageSize", "Page Size", 5,
                                       IntConstrain(1, 9)};
    Option<int, IntConstrain> shuangpinScheme{this, "ShuangpinScheme",
                                              "Shuangpin Scheme", 0,
                                              IntConstrain(0, 1)};
    Option<int, IntConstrain> fuzzyFlags{this, "FuzzyFlags", "Fuzzy Flags",
                                         0xFF, IntConstrain(0, 0x7FF)};);
} // namespace fcitx

namespace xiaoxiong_ubuntu {

class XiaoXiongCandidateList;

// Fcitx5 输入法引擎外壳：持有一个共享核心引擎实例（与 macOS EngineService、
// Windows Server 的单引擎模型一致），按键经 xx_engine_process_key 处理，
// 返回的 JSON 状态驱动 preedit 与候选列表更新。
class XiaoXiongEngine : public fcitx::InputMethodEngine {
public:
    explicit XiaoXiongEngine(fcitx::AddonManager* manager);
    ~XiaoXiongEngine() override;

    // InputMethodEngine 接口
    void activate(const fcitx::InputMethodEntry& entry,
                  fcitx::InputContextEvent& event) override;
    void deactivate(const fcitx::InputMethodEntry& entry,
                    fcitx::InputContextEvent& event) override;
    void reset(const fcitx::InputMethodEntry& entry,
               fcitx::InputContextEvent& event) override;
    void keyEvent(const fcitx::InputMethodEntry& entry,
                  fcitx::KeyEvent& keyEvent) override;
    std::string subMode(const fcitx::InputMethodEntry& entry,
                        fcitx::InputContext& inputContext) override;

    const fcitx::Configuration* getConfig() const override;
    void setConfig(const fcitx::RawConfig& config) override;
    void reloadConfig() override;

    // 供候选词回调与候选列表翻页使用
    void selectCandidate(fcitx::InputContext* ic, int pageIndex);
    void selectAssociation(fcitx::InputContext* ic, int assocIndex);
    // 候选列表的鼠标滚轮/翻页按钮触发的翻页与移位：只刷新列表自身，
    // 不动 InputPanel 的其它部分（调用方正处在 UI 的事件处理中）。
    bool stepCandidateList(XiaoXiongCandidateList* list, uint32_t keyKind);

private:
    std::string userDictPath() const;
    std::vector<std::string> fullDictCandidates() const;
    EngineState currentState();
    EngineState processKeyRaw(uint32_t keyKind, uint32_t codepoint);
    bool willConsume(uint32_t keyKind, uint32_t codepoint);
    void applyConfigToEngine(XxEngine* engine) const;
    void applyStateToContext(fcitx::InputContext* ic, const EngineState& state);
    void clearContext(fcitx::InputContext* ic);
    void ensureActiveContext(fcitx::InputContext* ic);
    void maybeSwapFullEngine();
    void cycleShuangpin(fcitx::InputContext* ic);
    // 自绘候选窗（见 CandidateWindow）：初始化失败时回退 classicui。
    bool ensureOwnWindow();
    void showOwnWindow(fcitx::InputContext* ic);
    void hideOwnWindow();

    fcitx::XiaoXiongConfig config_;
    XxEngine* engine_ = nullptr;
    std::atomic<XxEngine*> pendingFullEngine_{nullptr};
    std::thread fullDictThread_;
    fcitx::TrackableObjectReference<fcitx::InputContext> activeIc_;
    fcitx::AddonManager* manager_ = nullptr;
    CandidateWindow candidateWindow_;
    bool ownWindowTried_ = false;
    bool ownWindowOk_ = false;
    fcitx::TrackableObjectReference<fcitx::InputContext> shownIc_;
    bool chineseModeCache_ = true;
    // Shift 单击切换中英的状态机（与 macOS pendingShiftTap / Windows shiftTapClean 同语义）
    bool pendingShift_ = false;
    bool shiftClean_ = false;
    bool hasLastState_ = false;
    EngineState lastState_;
};

} // namespace xiaoxiong_ubuntu

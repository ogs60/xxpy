#include "XiaoXiongEngine.h"

#include <cstdlib>
#include <filesystem>
#include <utility>
#include <fcitx-utils/key.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/event.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/text.h>

#include "KeyMap.h"

namespace xiaoxiong_ubuntu {
namespace {

// 数据目录：$XDG_DATA_HOME/xiaoxiong 或 ~/.local/share/xiaoxiong。
std::string dataDir() {
    const char* xdg = std::getenv("XDG_DATA_HOME");
    std::filesystem::path base;
    if (xdg && xdg[0]) {
        base = xdg;
    } else {
        const char* home = std::getenv("HOME");
        if (!home || !home[0]) return {};
        base = std::filesystem::path(home) / ".local" / "share";
    }
    return (base / "xiaoxiong").string();
}

std::string displayText(const CandidateItem& item) {
    // 候选格只显示词本身（与搜狗一致）：核心的 annotation 多为分类标签
    // （英文/联想/计算结果/拆字说明等），拼在词后会把格子撑长、看起来很乱。
    // 多音字注音同理不在候选格展示，靠词频排序区分。
    return item.text;
}

std::string pageLabel(int pageIndex) {
    // 数字键选词顺序为 1..9,0（与 fcitx digitSelection 一致），页大小上限 9。
    static const char* kLabels[] = {"1", "2", "3", "4", "5",
                                    "6", "7", "8", "9", "0"};
    if (pageIndex < 0 || pageIndex >= 10) return {};
    return kLabels[pageIndex];
}

std::string readEnginePreeditForDebug(XxEngine* engine) {
    if (!engine) return {};
    EngineState st;
    if (char* json = xx_engine_state_json(engine)) {
        ParseEngineState(json, st);
        xx_string_free(json);
    }
    return st.preedit;
}

} // namespace

// 候选词：点击时把页内索引交给引擎（上屏组词选词或联想选词）。
class XiaoXiongCandidateWord : public fcitx::CandidateWord {
public:
    enum class Kind { Candidate, Association };

    XiaoXiongCandidateWord(XiaoXiongEngine* engine, Kind kind,
                          const CandidateItem& item, int pageIndex)
        : fcitx::CandidateWord(fcitx::Text(displayText(item))),
          engine_(engine), kind_(kind), pageIndex_(pageIndex) {}

    void select(fcitx::InputContext* ic) const override {
        if (!engine_ || !ic) return;
        if (kind_ == Kind::Association) {
            engine_->selectAssociation(ic, pageIndex_);
        } else {
            engine_->selectCandidate(ic, pageIndex_);
        }
    }

private:
    XiaoXiongEngine* engine_;
    Kind kind_;
    int pageIndex_;
};

// 当前页候选列表：只持有核心返回的当前页词条；UI 的翻页/移位按钮通过
// stepCandidateList 回到核心走一次 PAGE_UP/DOWN 或 SELECT_PREV/NEXT 再重填。
class XiaoXiongCandidateList : public fcitx::CandidateList,
                               public fcitx::PageableCandidateList,
                               public fcitx::CursorMovableCandidateList {
public:
    XiaoXiongCandidateList(XiaoXiongEngine* engine,
                           const std::vector<CandidateItem>& items,
                           XiaoXiongCandidateWord::Kind kind, int page,
                           int totalPages, int highlighted)
        : engine_(engine), kind_(kind) {
        refillFrom(items, page, totalPages, highlighted);
    }

    void refillFrom(const std::vector<CandidateItem>& items, int page,
                    int totalPages, int highlighted) {
        words_.clear();
        labels_.clear();
        for (int i = 0; i < (int)items.size(); ++i) {
            words_.push_back(std::make_unique<XiaoXiongCandidateWord>(
                engine_, kind_, items[(size_t)i], i));
            labels_.push_back(fcitx::Text(pageLabel(i)));
        }
        page_ = page;
        totalPages_ = totalPages;
        cursor_ = highlighted;
    }

    // CandidateList
    const fcitx::Text& label(int idx) const override {
        return labels_[(size_t)idx];
    }
    const fcitx::CandidateWord& candidate(int idx) const override {
        return *words_[(size_t)idx];
    }
    int size() const override { return (int)words_.size(); }
    int cursorIndex() const override { return cursor_; }
    fcitx::CandidateLayoutHint layoutHint() const override {
        return fcitx::CandidateLayoutHint::Horizontal;
    }

    // PageableCandidateList
    bool hasPrev() const override { return page_ > 0; }
    bool hasNext() const override { return page_ + 1 < totalPages_; }
    void prev() override {
        if (engine_ && kind_ == XiaoXiongCandidateWord::Kind::Candidate)
            engine_->stepCandidateList(this, XX_KEY_PAGE_UP);
    }
    void next() override {
        usedNextBefore_ = true;
        if (engine_ && kind_ == XiaoXiongCandidateWord::Kind::Candidate)
            engine_->stepCandidateList(this, XX_KEY_PAGE_DOWN);
    }
    bool usedNextBefore() const override { return usedNextBefore_; }
    int totalPages() const override { return totalPages_; }
    int currentPage() const override { return page_; }
    void setPage(int page) override {
        // UI 鼠标滚轮可能直接跳页：逐页推动核心到目标页（核心页码有边界保护）。
        if (!engine_ || kind_ != XiaoXiongCandidateWord::Kind::Candidate)
            return;
        int guard = 0;
        while (page_ < page && guard++ < 64) {
            if (!engine_->stepCandidateList(this, XX_KEY_PAGE_DOWN)) break;
        }
        guard = 0;
        while (page_ > page && guard++ < 64) {
            if (!engine_->stepCandidateList(this, XX_KEY_PAGE_UP)) break;
        }
    }

    // CursorMovableCandidateList
    void prevCandidate() override {
        if (engine_ && kind_ == XiaoXiongCandidateWord::Kind::Candidate)
            engine_->stepCandidateList(this, XX_KEY_SELECT_PREV);
    }
    void nextCandidate() override {
        if (engine_ && kind_ == XiaoXiongCandidateWord::Kind::Candidate)
            engine_->stepCandidateList(this, XX_KEY_SELECT_NEXT);
    }

private:
    XiaoXiongEngine* engine_;
    XiaoXiongCandidateWord::Kind kind_;
    std::vector<std::unique_ptr<XiaoXiongCandidateWord>> words_;
    std::vector<fcitx::Text> labels_;
    int page_ = 0;
    int totalPages_ = 1;
    int cursor_ = -1;
    bool usedNextBefore_ = false;
};

// ------------------------- XiaoXiongEngine -------------------------

XiaoXiongEngine::XiaoXiongEngine(fcitx::AddonManager* manager)
    : manager_(manager) {
    // 进程内共享单个核心实例，先用内置词库毫秒级启动（避免切换输入法超时），
    // 后台线程异步加载完整词库，空闲时在 keyEvent 开头无缝替换（与 macOS 一致）。
    engine_ = xx_engine_new_empty();
    const std::string userPath = userDictPath();
    if (engine_) {
        if (!userPath.empty()) xx_engine_set_user_dict(engine_, userPath.c_str());
        applyConfigToEngine(engine_);
    }

    std::string fullPath;
    for (const auto& candidate : fullDictCandidates()) {
        if (std::filesystem::exists(candidate)) {
            fullPath = candidate;
            break;
        }
    }
    if (!fullPath.empty()) {
        fullDictThread_ = std::thread([this, fullPath, userPath]() {
            XxEngine* full = xx_engine_new_empty();
            if (!full) return;
            xx_engine_load_dict(full, fullPath.c_str());
            if (!userPath.empty())
                xx_engine_set_user_dict(full, userPath.c_str());
            XxEngine* expected = nullptr;
            if (!pendingFullEngine_.compare_exchange_strong(expected, full)) {
                xx_engine_free(full);
            }
        });
    }
}

XiaoXiongEngine::~XiaoXiongEngine() {
    if (fullDictThread_.joinable()) fullDictThread_.join();
    if (auto* pending = pendingFullEngine_.exchange(nullptr))
        xx_engine_free(pending);
    if (engine_) xx_engine_free(engine_);
}

std::string XiaoXiongEngine::userDictPath() const {
    const std::string dir = dataDir();
    if (dir.empty()) return {};
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (std::filesystem::path(dir) / "user_dict.tsv").string();
}

std::vector<std::string> XiaoXiongEngine::fullDictCandidates() const {
    std::vector<std::string> paths;
    if (const char* env = std::getenv("XIAOXIONG_DICT_PATH");
        env && env[0]) {
        paths.push_back(env);
    }
    const std::string dir = dataDir();
    if (!dir.empty())
        paths.push_back((std::filesystem::path(dir) / "full.tsv").string());
    // 系统级安装位置（install.sh --system 时词库装到 /usr/share/xiaoxiong）。
    paths.push_back("/usr/share/xiaoxiong/full.tsv");
#ifdef XIAOXIONG_PKGDATADIR
    paths.push_back(std::string(XIAOXIONG_PKGDATADIR) + "/xiaoxiong/full.tsv");
#endif
    return paths;
}

void XiaoXiongEngine::applyConfigToEngine(XxEngine* engine) const {
    if (!engine) return;
    xx_engine_set_shuangpin(
        engine, (uint32_t)config_.shuangpinScheme.value());
    xx_engine_set_fuzzy_flags(engine, (uint32_t)config_.fuzzyFlags.value());
    xx_engine_set_page_size(engine, (uint32_t)config_.pageSize.value());
}

EngineState XiaoXiongEngine::currentState() {
    EngineState state;
    if (!engine_) return state;
    if (char* json = xx_engine_state_json(engine_)) {
        ParseEngineState(json, state);
        xx_string_free(json);
    }
    chineseModeCache_ = state.chineseMode;
    if (state.preedit.empty() && state.rawInput.empty()) {
        // 保持 lastState_ 与真实状态一致（供联想态判定）
        lastState_ = state;
        hasLastState_ = true;
    }
    return state;
}

EngineState XiaoXiongEngine::processKeyRaw(uint32_t keyKind,
                                            uint32_t codepoint) {
    EngineState state;
    if (!engine_) return state;
    if (char* json = xx_engine_process_key(engine_, keyKind, codepoint)) {
        ParseEngineState(json, state);
        xx_string_free(json);
    }
    chineseModeCache_ = state.chineseMode;
    lastState_ = state;
    hasLastState_ = true;
    return state;
}

bool XiaoXiongEngine::willConsume(uint32_t keyKind, uint32_t codepoint) {
    if (!engine_) return false;
    return xx_engine_will_consume_key(engine_, keyKind, codepoint) != 0;
}

void XiaoXiongEngine::ensureActiveContext(fcitx::InputContext* ic) {
    auto* active = activeIc_.get();
    if (!ic || ic == active) return;
    if (std::getenv("XXPY_DEBUG")) {
        const std::string preedit = readEnginePreeditForDebug(engine_);
        std::fprintf(stderr,
                     "[xxpy] switchIC old=%p new=%p frontend=%s program=%s preedit='%s'\n",
                     static_cast<void*>(active), static_cast<void*>(ic),
                     std::string(ic->frontendName()).c_str(),
                     ic->program().c_str(), preedit.c_str());
    }
    // 焦点切换：旧框的自绘候选窗必须先收起，否则会悬在原地。
    hideOwnWindow();
    // 焦点切到另一个输入框：丢弃旧框未上屏的组词（单引擎模型，与 Windows 一致）。
    if (engine_) xx_engine_reset(engine_);
    activeIc_ = ic->watch();
    pendingShift_ = false;
    shiftClean_ = false;
    hasLastState_ = false;
    lastState_ = EngineState{};
}

bool XiaoXiongEngine::ensureOwnWindow() {
    if (ownWindowTried_) return ownWindowOk_;
    ownWindowTried_ = true;
    if (!manager_ || !manager_->instance()) return false;
    ownWindowOk_ =
        candidateWindow_.init(&manager_->instance()->eventLoop());
    if (!ownWindowOk_) return false;
    // 鼠标点选/滚轮翻页：命中后回到面板现行候选列表（与数字选词同一路径）。
    candidateWindow_.setCallbacks(
        [this](int index) {
            auto* ic = shownIc_.get();
            if (!ic) return;
            auto list = ic->inputPanel().candidateList();
            if (list && index >= 0 && index < list->size())
                list->candidate(index).select(ic);
        },
        [this](bool next) {
            auto* ic = shownIc_.get();
            if (!ic) return;
            auto list = ic->inputPanel().candidateList();
            auto* pageable = list ? list->toPageable() : nullptr;
            if (!pageable) return;
            if (next)
                pageable->next();
            else
                pageable->prev();
            showOwnWindow(ic); // stepCandidateList 已重填列表，立即重绘
        });
    return true;
}

void XiaoXiongEngine::hideOwnWindow() {
    if (std::getenv("XXPY_DEBUG")) {
        std::fprintf(stderr, "[xxpy] hideOwnWindow visible=%d\n",
                     candidateWindow_.visible() ? 1 : 0);
    }
    candidateWindow_.hide();
    shownIc_.unwatch();
}

void XiaoXiongEngine::showOwnWindow(fcitx::InputContext* ic) {
    if (!ic || !ensureOwnWindow()) return;
    auto& panel = ic->inputPanel();
    auto list = panel.candidateList();
    if (panel.empty() || !list || list->empty()) {
        hideOwnWindow();
        return;
    }
    CandidateWindow::State state;
    state.preedit = panel.preedit().toString();
    state.highlighted = list->cursorIndex();
    if (auto* pageable = list->toPageable()) {
        state.hasPrev = pageable->hasPrev();
        state.hasNext = pageable->hasNext();
    }
    state.items.reserve(static_cast<size_t>(list->size()));
    for (int i = 0; i < list->size(); ++i) {
        state.items.push_back(CandidateWindow::Item{
            list->label(i).toString(), list->candidate(i).text().toString()});
    }
    if (std::getenv("XXPY_DEBUG")) {
        std::fprintf(stderr, "[xxpy] showOwnWindow items=%zu preedit='%s'\n",
                     state.items.size(), state.preedit.c_str());
    }
    shownIc_ = ic->watch();
    const auto rect = ic->cursorRect();
    const double factor = candidateWindow_.rootFactorFor(
        std::string(ic->frontendName()), ic->scaleFactor(), rect.left(),
        rect.top());
    const CursorGeom logical{rect.left(), rect.top(), rect.width(),
                             rect.height()};
    // 渲染缩放与位置系数独立：XIM 前端位置系数为 1（矩形已是根坐标），
    // 但字号仍须乘显示缩放，否则窗口在物理根上显得太小。
    const double renderScale = candidateWindow_.renderScaleFor(
        std::string(ic->frontendName()), ic->scaleFactor(), rect.left(),
        rect.top());
    candidateWindow_.show(state, PhysicalFromLogical(logical, factor),
                          renderScale);
}

void XiaoXiongEngine::maybeSwapFullEngine() {
    XxEngine* pending = pendingFullEngine_.load();
    if (!pending || !engine_) return;
    const EngineState state = currentState();
    if (!state.preedit.empty() || !state.rawInput.empty() ||
        !state.associations.empty())
        return; // 组词进行中，等空闲再换（与 macOS installFullEngineWhenIdle 一致）
    const bool wasChinese = state.chineseMode;
    XxEngine* old = engine_;
    engine_ = pendingFullEngine_.exchange(nullptr);
    applyConfigToEngine(engine_);
    if (!wasChinese) {
        if (char* json = xx_engine_process_key(engine_, XX_KEY_TOGGLE_ENGLISH, 0))
            xx_string_free(json);
    }
    xx_engine_free(old);
    hasLastState_ = false;
}

const fcitx::Configuration* XiaoXiongEngine::getConfig() const {
    return &config_;
}

void XiaoXiongEngine::setConfig(const fcitx::RawConfig& config) {
    config_.load(config);
    if (engine_) applyConfigToEngine(engine_);
}

void XiaoXiongEngine::reloadConfig() {
    // 配置由 Fcitx5 框架在 setConfig 时下发，此处仅把当前值重新应用到核心。
    if (engine_) applyConfigToEngine(engine_);
}

void XiaoXiongEngine::clearContext(fcitx::InputContext* ic) {
    if (!ic) return;
    hideOwnWindow();
    auto& panel = ic->inputPanel();
    panel.reset();
    ic->updatePreedit();
    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
}

void XiaoXiongEngine::applyStateToContext(fcitx::InputContext* ic,
                                          const EngineState& state) {
    if (!ic) return;
    // 先上屏已提交文本（与 macOS applyState 的顺序一致），再刷新预编辑区。
    if (state.hasCommitted && !state.committedText.empty())
        ic->commitString(state.committedText);

    auto& panel = ic->inputPanel();
    panel.reset();

    if (!state.preedit.empty()) {
        fcitx::Text preedit(state.preedit);
        preedit.setCursor();
        panel.setPreedit(preedit);
        panel.setClientPreedit(preedit);
        // 不设 AuxUp 显示原始拼音：classicui 会把 AuxUp 与 Preedit 拼在同一行，
        // 导致 "nihao" 与 "ni'hao" 重复出现；核心 preedit 本身已带分词标记。
        panel.setCandidateList(std::make_unique<XiaoXiongCandidateList>(
            this, state.candidates, XiaoXiongCandidateWord::Kind::Candidate,
            state.page, state.totalPages, state.highlightedIndex));
    } else if (!state.associations.empty()) {
        // 联想态不加顶部说明行（搜狗式干净候选行，数字标签已说明选词方式）。
        panel.setCandidateList(std::make_unique<XiaoXiongCandidateList>(
            this, state.associations,
            XiaoXiongCandidateWord::Kind::Association, 0, 1, -1));
    }

    if (std::getenv("XXPY_DEBUG")) {
        std::fprintf(stderr,
                     "[xxpy] applyState preedit='%s' candidates=%zu assoc=%zu own=%d\n",
                     state.preedit.c_str(), state.candidates.size(),
                     state.associations.size(), ensureOwnWindow() ? 1 : 0);
    }
    // 空面板时 Fcitx 可能不再触发自定义回调，自绘窗直接同步收起。
    if (state.preedit.empty() && state.associations.empty())
        hideOwnWindow();
    // 自绘候选窗接管面板显示（classicui 不再绘制本 IC 的候选窗）；
    // 初始化失败时不设回调，保持 classicui 原有渲染回退。
    if (ensureOwnWindow()) {
        panel.setCustomInputPanelCallback(
            [this](fcitx::InputContext* ic) { showOwnWindow(ic); });
    }
    ic->updatePreedit();
    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
}

std::string XiaoXiongEngine::subMode(const fcitx::InputMethodEntry&,
                                     fcitx::InputContext&) {
    return chineseModeCache_ ? "拼音" : "英文";
}

void XiaoXiongEngine::activate(const fcitx::InputMethodEntry&,
                               fcitx::InputContextEvent& event) {
    auto* ic = event.inputContext();
    if (std::getenv("XXPY_DEBUG")) {
        std::fprintf(stderr, "[xxpy] activate ic=%p frontend=%s program=%s\n",
                     static_cast<void*>(ic),
                     ic ? std::string(ic->frontendName()).c_str() : "(null)",
                     ic ? ic->program().c_str() : "(null)");
    }
    ensureActiveContext(ic);
    maybeSwapFullEngine();
}

void XiaoXiongEngine::deactivate(const fcitx::InputMethodEntry& entry,
                                 fcitx::InputContextEvent& event) {
    auto* ic = event.inputContext();
    if (std::getenv("XXPY_DEBUG")) {
        std::fprintf(stderr,
                     "[xxpy] deactivate ic=%p active=%p frontend=%s program=%s\n",
                     static_cast<void*>(ic),
                     static_cast<void*>(activeIc_.get()),
                     ic ? std::string(ic->frontendName()).c_str() : "(null)",
                     ic ? ic->program().c_str() : "(null)");
    }
    reset(entry, event);
    if (ic == activeIc_.get()) activeIc_.unwatch();
}

void XiaoXiongEngine::reset(const fcitx::InputMethodEntry&,
                            fcitx::InputContextEvent& event) {
    auto* ic = event.inputContext();
    auto* active = activeIc_.get();
    // 单引擎共享模型下，非当前活跃输入框的 reset/deactivate 不得清空活跃框的组词。
    const bool affectsActive = !active || ic == active;
    if (std::getenv("XXPY_DEBUG")) {
        const std::string preedit = readEnginePreeditForDebug(engine_);
        std::fprintf(stderr,
                     "[xxpy] reset ic=%p active=%p affects=%d frontend=%s program=%s preedit='%s'\n",
                     static_cast<void*>(ic), static_cast<void*>(active),
                     affectsActive ? 1 : 0,
                     ic ? std::string(ic->frontendName()).c_str() : "(null)",
                     ic ? ic->program().c_str() : "(null)", preedit.c_str());
    }
    if (!affectsActive) {
        if (ic) {
            auto& panel = ic->inputPanel();
            panel.reset();
            ic->updatePreedit();
            ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
        }
        return;
    }
    if (engine_) xx_engine_reset(engine_);
    pendingShift_ = false;
    shiftClean_ = false;
    hasLastState_ = false;
    lastState_ = EngineState{};
    clearContext(ic);
}

void XiaoXiongEngine::selectCandidate(fcitx::InputContext* ic,
                                      int pageIndex) {
    if (!ic || !engine_ || pageIndex < 0) return;
    ensureActiveContext(ic);
    EngineState state;
    if (char* json =
            xx_engine_select_candidate(engine_, (uint32_t)pageIndex)) {
        ParseEngineState(json, state);
        xx_string_free(json);
    }
    chineseModeCache_ = state.chineseMode;
    lastState_ = state;
    hasLastState_ = true;
    if (state.handled) applyStateToContext(ic, state);
}

void XiaoXiongEngine::selectAssociation(fcitx::InputContext* ic,
                                        int assocIndex) {
    if (!ic || assocIndex < 0) return;
    ensureActiveContext(ic);
    const EngineState state = processKeyRaw(XX_KEY_SELECT_ASSOC,
                                            (uint32_t)assocIndex);
    if (state.handled) applyStateToContext(ic, state);
}

bool XiaoXiongEngine::stepCandidateList(XiaoXiongCandidateList* list,
                                        uint32_t keyKind) {
    if (!list || !engine_) return false;
    if (!willConsume(keyKind, 0)) return false;
    const EngineState state = processKeyRaw(keyKind, 0);
    list->refillFrom(state.candidates, state.page, state.totalPages,
                     state.highlightedIndex);
    return true;
}

void XiaoXiongEngine::cycleShuangpin(fcitx::InputContext* ic) {
    const int next = config_.shuangpinScheme.value() == XX_SHUANGPIN_SOGOU
                         ? XX_SHUANGPIN_FULL
                         : XX_SHUANGPIN_SOGOU;
    config_.shuangpinScheme.setValue(next);
    if (engine_) xx_engine_set_shuangpin(engine_, (uint32_t)next);
    // 方案切换后若正在组词，刷新一次候选列表（与 macOS refreshOrShowSchemeToast 一致）。
    if (ic && hasLastState_ && !lastState_.preedit.empty())
        applyStateToContext(ic, currentState());
}

void XiaoXiongEngine::keyEvent(const fcitx::InputMethodEntry&,
                               fcitx::KeyEvent& keyEvent) {
    auto* ic = keyEvent.inputContext();
    if (!ic || !engine_) return;
    if (std::getenv("XXPY_DEBUG")) {
        std::fprintf(stderr, "[xxpy] keyEvent sym=%lu release=%d\n",
                     static_cast<unsigned long>(keyEvent.key().sym()),
                     keyEvent.isRelease() ? 1 : 0);
    }
    ensureActiveContext(ic);
    maybeSwapFullEngine();

    const fcitx::Key key = keyEvent.key();
    const fcitx::KeySym sym = key.sym();
    // 修饰键状态取归一化(rawKey/origKey)三份并集：key() 归一化会丢弃
    // CapsLock 位，仅看 key() 会漏判大写锁定（实测 GTK 前端如此）。
    const uint32_t stateBits =
        static_cast<uint32_t>(key.states()) |
        static_cast<uint32_t>(keyEvent.rawKey().states()) |
        static_cast<uint32_t>(keyEvent.origKey().states());
    const bool isShift = IsShiftSym(sym);

    if (keyEvent.isRelease()) {
        if (isShift && pendingShift_) {
            const bool clean = shiftClean_ && !HasCtrlAltSuper(stateBits);
            pendingShift_ = false;
            shiftClean_ = false;
            if (clean) {
                // Shift 单击（按下/松开间无其他键）切换中英，与 macOS/Windows 一致。
                const EngineState state =
                    processKeyRaw(XX_KEY_TOGGLE_ENGLISH, 0);
                keyEvent.filterAndAccept();
                applyStateToContext(ic, state);
            }
        }
        return;
    }

    if (isShift) {
        pendingShift_ = true;
        shiftClean_ = !HasCtrlAltSuper(stateBits);
        return; // 修饰键按下本身不拦截
    }
    if (pendingShift_) shiftClean_ = false;

    if (IsToggleShuangpinKey(sym, stateBits)) {
        cycleShuangpin(ic);
        keyEvent.filterAndAccept();
        return;
    }

    const bool assocShowing = hasLastState_ && lastState_.preedit.empty() &&
                              !lastState_.associations.empty();

    // Ctrl/Alt/Super 快捷键与 CapsLock 大写英文透传（与 macOS 外壳一致）。
    if (HasCtrlAltSuper(stateBits) || HasCapsLock(stateBits)) {
        if (assocShowing) {
            const EngineState state = processKeyRaw(XX_KEY_ESCAPE, 0);
            applyStateToContext(ic, state);
        }
        return;
    }

    const uint32_t unicode = fcitx::Key::keySymToUnicode(sym);
    const MappedKey mapped = MapKey(sym, unicode, stateBits);

    if (assocShowing) {
        if (mapped.kind == XX_KEY_CHAR && unicode >= '1' && unicode <= '5') {
            const uint32_t idx = unicode - '1';
            if (willConsume(XX_KEY_SELECT_ASSOC, idx)) {
                const EngineState state =
                    processKeyRaw(XX_KEY_SELECT_ASSOC, idx);
                keyEvent.filterAndAccept();
                applyStateToContext(ic, state);
                return;
            }
        }
        if (mapped.kind != XX_KEY_ESCAPE) {
            // 其他键自动收起联想，然后继续正常处理本次按键。
            const EngineState state = processKeyRaw(XX_KEY_ESCAPE, 0);
            applyStateToContext(ic, state);
        }
    }

    if (mapped.kind == 0) return;
    // 只读预判：不消费的按键直接透传给应用（与 macOS/Windows 外壳一致）。
    if (!willConsume(mapped.kind, mapped.codepoint)) return;

    const EngineState state = processKeyRaw(mapped.kind, mapped.codepoint);
    keyEvent.filterAndAccept();
    applyStateToContext(ic, state);
}

class XiaoXiongEngineFactory : public fcitx::AddonFactory {
public:
    fcitx::AddonInstance* create(fcitx::AddonManager* manager) override {
        return new XiaoXiongEngine(manager);
    }
};

} // namespace xiaoxiong_ubuntu

FCITX_ADDON_FACTORY(xiaoxiong_ubuntu::XiaoXiongEngineFactory)

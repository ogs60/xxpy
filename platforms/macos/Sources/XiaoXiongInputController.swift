import Cocoa
import InputMethodKit

struct EngineCandidate: Decodable {
    let text: String
    let pinyin: String
    let annotation: String
}

struct EngineState: Decodable {
    let chinese_mode: Bool
    let handled: Bool
    let raw_input: String
    let preedit: String
    let highlighted_index: Int
    let page: Int
    let total_pages: Int
    let total_candidates: Int
    let committed_text: String?
    let candidates: [EngineCandidate]
    let associations: [EngineCandidate]?
}

/// 进程内共享内核实例：主线程先用内置词库毫秒级启动（防止 macOS TIS 切换握手超时），
/// 后台异步加载完整词库后在空闲态无缝切换并保持中英/双拼/模糊音/页大小状态一致。
final class EngineService {
    static let shared = EngineService()

    static let shuangpinSchemes: [(id: UInt32, title: String)] = [
        (XX_SHUANGPIN_FULL, "全拼"),
        (XX_SHUANGPIN_SOGOU, "小熊双拼"),
    ]

    static let fuzzyOptions: [(bit: UInt32, title: String)] = [
        (0, "zh / z"),
        (1, "ch / c"),
        (2, "sh / s"),
        (3, "an / ang"),
        (4, "en / eng"),
        (5, "in / ing"),
        (6, "ian / iang"),
        (7, "uan / uang"),
        (8, "n / l"),
        (9, "f / h"),
        (10, "r / l"),
    ]

    static let pageSizeOptions: [UInt32] = [5, 6, 7, 8, 9]

    private static let shuangpinPrefKey = "shuangpin_scheme"
    private static let fuzzyFlagsPrefKey = "fuzzy_flags"
    private static let pageSizePrefKey = "page_size"

    private(set) var engine: OpaquePointer?
    private(set) var shuangpinScheme: UInt32 = XX_SHUANGPIN_FULL
    private(set) var hasCustomFuzzyFlags: Bool = false
    private(set) var fuzzyFlags: UInt32 = 0
    private(set) var pageSize: UInt32 = 5

    private init() {
        loadPreferences()

        engine = xx_engine_new_empty()
        let userDictPath = resolveUserDictPath()

        if let engine {
            if let userDictPath {
                userDictPath.withCString { cPath in
                    _ = xx_engine_set_user_dict(engine, cPath)
                }
            }
            applySettings(to: engine)
        }

        // 后台线程加载完整词库 full.tsv，避免阻塞主线程导致切换输入法超时
        if let fullDictPath = Bundle.main.path(forResource: "full", ofType: "tsv") {
            DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                guard let fullEngine = xx_engine_new_empty() else { return }
                fullDictPath.withCString { cPath in
                    _ = xx_engine_load_dict(fullEngine, cPath)
                }
                if let userDictPath {
                    userDictPath.withCString { cPath in
                        _ = xx_engine_set_user_dict(fullEngine, cPath)
                    }
                }
                DispatchQueue.main.async {
                    self?.installFullEngineWhenIdle(fullEngine)
                }
            }
        }
    }

    private func resolveUserDictPath() -> String? {
        FileManager.default
            .urls(for: .applicationSupportDirectory, in: .userDomainMask)
            .first
            .map { base -> String in
                let dir = base.appendingPathComponent("XiaoXiongPinyin", isDirectory: true)
                try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
                return dir.appendingPathComponent("user_dict.tsv").path
            }
    }

    private func loadPreferences() {
        let defaults = UserDefaults.standard
        let savedScheme = UInt32(max(0, defaults.integer(forKey: Self.shuangpinPrefKey)))
        shuangpinScheme = savedScheme <= XX_SHUANGPIN_SOGOU ? savedScheme : XX_SHUANGPIN_FULL

        if defaults.object(forKey: Self.fuzzyFlagsPrefKey) != nil {
            hasCustomFuzzyFlags = true
            fuzzyFlags = UInt32(max(0, defaults.integer(forKey: Self.fuzzyFlagsPrefKey))) & 0x7FF
        }

        if defaults.object(forKey: Self.pageSizePrefKey) != nil {
            let savedPageSize = UInt32(max(1, defaults.integer(forKey: Self.pageSizePrefKey)))
            pageSize = min(max(savedPageSize, 1), 9)
        }
    }

    private func applySettings(to target: OpaquePointer) {
        xx_engine_set_shuangpin(target, shuangpinScheme)
        if hasCustomFuzzyFlags {
            xx_engine_set_fuzzy_flags(target, fuzzyFlags)
        }
        xx_engine_set_page_size(target, pageSize)
    }

    func setShuangpinScheme(_ scheme: UInt32) {
        let valid = scheme <= XX_SHUANGPIN_SOGOU ? scheme : XX_SHUANGPIN_FULL
        shuangpinScheme = valid
        UserDefaults.standard.set(Int(valid), forKey: Self.shuangpinPrefKey)
        if let engine {
            xx_engine_set_shuangpin(engine, valid)
        }
    }

    @discardableResult
    func cycleShuangpinScheme() -> UInt32 {
        let next = (shuangpinScheme == XX_SHUANGPIN_FULL) ? XX_SHUANGPIN_SOGOU : XX_SHUANGPIN_FULL
        setShuangpinScheme(next)
        return next
    }

    func toggleFuzzyFlag(bit: UInt32) {
        guard bit <= 10 else { return }
        hasCustomFuzzyFlags = true
        fuzzyFlags ^= (1 << bit)
        UserDefaults.standard.set(Int(fuzzyFlags), forKey: Self.fuzzyFlagsPrefKey)
        if let engine {
            xx_engine_set_fuzzy_flags(engine, fuzzyFlags)
        }
    }

    func setPageSize(_ size: UInt32) {
        let valid = min(max(size, 1), 9)
        pageSize = valid
        UserDefaults.standard.set(Int(valid), forKey: Self.pageSizePrefKey)
        if let engine {
            xx_engine_set_page_size(engine, valid)
        }
    }

    func currentShuangpinTitle() -> String {
        Self.shuangpinSchemes.first(where: { $0.id == shuangpinScheme })?.title ?? "全拼"
    }

    func currentState() -> EngineState? {
        guard let engine, let cStr = xx_engine_state_json(engine) else { return nil }
        defer { xx_string_free(cStr) }
        guard let data = String(cString: cStr).data(using: .utf8) else { return nil }
        return try? JSONDecoder().decode(EngineState.self, from: data)
    }

    private func installFullEngineWhenIdle(_ fullEngine: OpaquePointer) {
        var preserveChineseMode = true
        if let st = currentState() {
            preserveChineseMode = st.chinese_mode
            let hasAssoc = !(st.associations?.isEmpty ?? true)
            if !st.raw_input.isEmpty || !st.preedit.isEmpty || hasAssoc {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in
                    self?.installFullEngineWhenIdle(fullEngine)
                }
                return
            }
        }

        let old = engine
        engine = fullEngine
        applySettings(to: fullEngine)
        if !preserveChineseMode {
            if let cStr = xx_engine_process_key(fullEngine, XX_KEY_TOGGLE_ENGLISH, 0) {
                xx_string_free(cStr)
            }
        }
        if let old {
            xx_engine_free(old)
        }
    }

    deinit {
        if let engine {
            xx_engine_free(engine)
        }
    }
}

@objc(XiaoXiongInputController)
final class XiaoXiongInputController: IMKInputController {
    private var panel: CandidatePanel { CandidatePanel.shared }
    private var pendingShiftTap = false
    private var hasMarkedText = false
    private var afterDigit = false
    private var currentState: EngineState?

    private var isComposing: Bool {
        !(currentState?.preedit.isEmpty ?? true)
    }

    private var isAssocShowing: Bool {
        !isComposing && !(currentState?.associations?.isEmpty ?? true)
    }

    override func recognizedEvents(_ sender: Any!) -> Int {
        let mask: NSEvent.EventTypeMask = [.keyDown, .flagsChanged]
        return Int(mask.rawValue)
    }

    override func activateServer(_ sender: Any!) {
        super.activateServer(sender)
        pendingShiftTap = false
        afterDigit = false
        currentState = EngineService.shared.currentState()

        panel.onSelectCandidate = { [weak self] idx in
            self?.handleCandidateClicked(index: idx)
        }
        panel.onRightClick = { [weak self] in
            self?.cycleShuangpinFromUI()
        }
        panel.onPageWheel = { [weak self] nextPage in
            self?.handleCandidateWheel(nextPage: nextPage)
        }
    }

    override func deactivateServer(_ sender: Any!) {
        pendingShiftTap = false
        afterDigit = false
        if let engine = EngineService.shared.engine {
            xx_engine_reset(engine)
        }
        currentState = EngineService.shared.currentState()
        hasMarkedText = false
        panel.hide()
        super.deactivateServer(sender)
    }

    override func commitComposition(_ sender: Any!) {
        pendingShiftTap = false
        afterDigit = false
        guard let engine = EngineService.shared.engine else {
            super.commitComposition(sender)
            return
        }
        guard let cStr = xx_engine_process_key(engine, XX_KEY_ENTER, 0) else {
            super.commitComposition(sender)
            return
        }
        defer { xx_string_free(cStr) }
        if let state = decodeState(cStr), let client = sender as? IMKTextInput {
            currentState = state
            applyCommittedAndClearMarkedText(state.committed_text, client: client)
        }
        panel.hide()
    }

    override func menu() -> NSMenu! {
        let m = NSMenu(title: "小熊拼音")
        let svc = EngineService.shared

        // 1. 拼音方案
        for itemInfo in EngineService.shuangpinSchemes {
            let item = NSMenuItem(
                title: itemInfo.title,
                action: #selector(selectShuangpinScheme(_:)),
                keyEquivalent: ""
            )
            item.tag = Int(itemInfo.id)
            item.state = (itemInfo.id == svc.shuangpinScheme) ? .on : .off
            item.target = self
            m.addItem(item)
        }

        m.addItem(.separator())

        // 2. 每页候选数子菜单
        let pageMenu = NSMenu(title: "每页候选数")
        for count in EngineService.pageSizeOptions {
            let item = NSMenuItem(
                title: "\(count) 个",
                action: #selector(selectPageSize(_:)),
                keyEquivalent: ""
            )
            item.tag = Int(count)
            item.state = (count == svc.pageSize) ? .on : .off
            item.target = self
            pageMenu.addItem(item)
        }
        let pageParent = NSMenuItem(title: "每页候选数", action: nil, keyEquivalent: "")
        pageParent.submenu = pageMenu
        m.addItem(pageParent)

        // 3. 模糊音设置子菜单
        let fuzzyMenu = NSMenu(title: "模糊音")
        for opt in EngineService.fuzzyOptions {
            let item = NSMenuItem(
                title: opt.title,
                action: #selector(toggleFuzzyOption(_:)),
                keyEquivalent: ""
            )
            item.tag = Int(opt.bit)
            let enabled = svc.hasCustomFuzzyFlags && ((svc.fuzzyFlags & (1 << opt.bit)) != 0)
            item.state = enabled ? .on : .off
            item.target = self
            fuzzyMenu.addItem(item)
        }
        let fuzzyParent = NSMenuItem(title: "模糊音", action: nil, keyEquivalent: "")
        fuzzyParent.submenu = fuzzyMenu
        m.addItem(fuzzyParent)

        return m
    }

    @objc private func selectShuangpinScheme(_ sender: NSMenuItem) {
        let scheme = UInt32(max(0, sender.tag))
        EngineService.shared.setShuangpinScheme(scheme)
        refreshOrShowSchemeToast()
    }

    @objc private func selectPageSize(_ sender: NSMenuItem) {
        let size = UInt32(max(1, sender.tag))
        EngineService.shared.setPageSize(size)
        if let client = client() {
            panel.showToast(
                title: "小熊拼音",
                message: "每页候选数已设为 \(EngineService.shared.pageSize) 个",
                cursorRect: cursorRect(for: client)
            )
        }
    }

    @objc private func toggleFuzzyOption(_ sender: NSMenuItem) {
        let bit = UInt32(max(0, sender.tag))
        EngineService.shared.toggleFuzzyFlag(bit: bit)
        if isComposing, let client = client(), let st = EngineService.shared.currentState() {
            applyState(st, client: client)
        }
    }

    override func handle(_ event: NSEvent!, client sender: Any!) -> Bool {
        guard let event, let engine = EngineService.shared.engine else {
            return false
        }

        if event.type == .flagsChanged {
            return handleFlagsChanged(event, engine: engine, client: sender)
        }

        guard event.type == .keyDown else {
            return false
        }
        pendingShiftTap = false

        // Ctrl+Shift+D 切换全拼/小熊双拼
        let relevantMods = event.modifierFlags.intersection([.command, .control, .option, .shift])
        if relevantMods == [.control, .shift],
           event.charactersIgnoringModifiers?.lowercased() == "d" {
            EngineService.shared.cycleShuangpinScheme()
            refreshOrShowSchemeToast(explicitClient: sender as? IMKTextInput)
            return true
        }

        // 忽略 Cmd / Ctrl / Option 快捷键
        let mods = event.modifierFlags.intersection([.command, .control, .option])
        if !mods.isEmpty {
            if isAssocShowing { dismissAssociations(engine: engine) }
            afterDigit = false
            return false
        }

        // CapsLock 透传大写英文
        if event.modifierFlags.contains(.capsLock) {
            if isAssocShowing { dismissAssociations(engine: engine) }
            afterDigit = false
            return false
        }

        // 联想态：Esc 收起，1-5 直接选联想词，其他键自动收起并继续正常处理
        if isAssocShowing {
            if event.keyCode == 53 { // Escape
                dismissAssociations(engine: engine)
                return true
            }
            if let chars = event.characters, chars.count == 1,
               let scalar = chars.unicodeScalars.first,
               scalar.value >= 0x31 && scalar.value <= 0x35 { // '1'..'5'
                let idx = scalar.value - 0x31
                if xx_engine_will_consume_key(engine, XX_KEY_SELECT_ASSOC, idx) != 0 {
                    return dispatchEngineKey(engine: engine, keyKind: XX_KEY_SELECT_ASSOC, codepoint: idx, client: sender)
                }
            }
            dismissAssociations(engine: engine)
        }

        let (keyKind, codepoint) = mapEvent(event)
        guard keyKind != 0 else {
            afterDigit = false
            return false
        }

        // 数字后紧跟 '.' / ':' 透传为半角小数点/冒号
        if !isComposing && !isAssocShowing && afterDigit &&
            keyKind == XX_KEY_CHAR && (codepoint == 0x2E || codepoint == 0x3A) {
            afterDigit = false
            return false
        }

        // 使用只读预判接口避免无谓的状态变更与 JSON 序列化
        if xx_engine_will_consume_key(engine, keyKind, codepoint) == 0 {
            if !isComposing && !isAssocShowing && (currentState?.chinese_mode ?? true) &&
                keyKind == XX_KEY_CHAR && codepoint >= 0x30 && codepoint <= 0x39 {
                afterDigit = true
            } else {
                afterDigit = false
            }
            return false
        }

        return dispatchEngineKey(engine: engine, keyKind: keyKind, codepoint: codepoint, client: sender)
    }

    private func handleFlagsChanged(_ event: NSEvent, engine: OpaquePointer, client sender: Any!) -> Bool {
        let relevant = event.modifierFlags.intersection([.shift, .command, .control, .option])
        if relevant == [.shift] {
            pendingShiftTap = true
            return false
        }
        if pendingShiftTap && relevant.isEmpty {
            pendingShiftTap = false
            guard let cStr = xx_engine_process_key(engine, XX_KEY_TOGGLE_ENGLISH, 0) else {
                return false
            }
            defer { xx_string_free(cStr) }
            if let state = decodeState(cStr) {
                currentState = state
                afterDigit = false
                if let client = sender as? IMKTextInput {
                    applyCommittedAndClearMarkedText(state.committed_text, client: client)
                    panel.showModeToast(chineseMode: state.chinese_mode, cursorRect: cursorRect(for: client))
                }
            }
            return false
        }
        pendingShiftTap = false
        return false
    }

    private func handleCandidateClicked(index: Int) {
        guard index >= 0, let engine = EngineService.shared.engine, let client = client() else { return }
        if isComposing {
            guard let cStr = xx_engine_select_candidate(engine, UInt32(index)) else { return }
            defer { xx_string_free(cStr) }
            if let state = decodeState(cStr), state.handled {
                applyState(state, client: client)
            }
        } else if isAssocShowing {
            _ = dispatchEngineKey(engine: engine, keyKind: XX_KEY_SELECT_ASSOC, codepoint: UInt32(index), client: client)
        }
    }

    private func handleCandidateWheel(nextPage: Bool) {
        guard isComposing, let engine = EngineService.shared.engine, let client = client() else { return }
        let kind: UInt32 = nextPage ? XX_KEY_PAGE_DOWN : XX_KEY_PAGE_UP
        _ = dispatchEngineKey(engine: engine, keyKind: kind, codepoint: 0, client: client)
    }

    private func cycleShuangpinFromUI() {
        EngineService.shared.cycleShuangpinScheme()
        refreshOrShowSchemeToast()
    }

    private func refreshOrShowSchemeToast(explicitClient: IMKTextInput? = nil) {
        let targetClient = explicitClient ?? client()
        if isComposing, let targetClient, let st = EngineService.shared.currentState() {
            applyState(st, client: targetClient)
            return
        }
        if let targetClient {
            panel.showToast(
                title: "拼音方案已切换 (Ctrl+Shift+D / 右键候选窗)",
                message: "当前：\(EngineService.shared.currentShuangpinTitle())",
                cursorRect: cursorRect(for: targetClient)
            )
        }
    }

    private func dismissAssociations(engine: OpaquePointer) {
        if let cStr = xx_engine_process_key(engine, XX_KEY_ESCAPE, 0) {
            if let st = decodeState(cStr) {
                currentState = st
            }
            xx_string_free(cStr)
        }
        panel.hide()
    }

    private func dispatchEngineKey(
        engine: OpaquePointer,
        keyKind: UInt32,
        codepoint: UInt32,
        client sender: Any!
    ) -> Bool {
        guard let cStr = xx_engine_process_key(engine, keyKind, codepoint) else {
            return false
        }
        defer { xx_string_free(cStr) }

        guard let state = decodeState(cStr) else {
            return false
        }
        currentState = state
        if !state.handled {
            if !isComposing && !isAssocShowing {
                panel.hide()
            }
            return false
        }

        if let client = sender as? IMKTextInput {
            applyState(state, client: client)
        }
        return true
    }

    private func applyState(_ state: EngineState, client: IMKTextInput) {
        currentState = state
        afterDigit = false

        if state.preedit.isEmpty {
            applyCommittedAndClearMarkedText(state.committed_text, client: client)
            if let assocs = state.associations, !assocs.isEmpty {
                panel.show(
                    header: "联想 · 按1-5选词",
                    items: assocs,
                    highlightedIndex: -1,
                    page: 0,
                    totalPages: 1,
                    cursorRect: cursorRect(for: client)
                )
            } else {
                panel.hide()
            }
        } else {
            if let committed = state.committed_text, !committed.isEmpty {
                client.insertText(committed, replacementRange: NSRange(location: NSNotFound, length: NSNotFound))
            }
            let nsPreedit = state.preedit as NSString
            client.setMarkedText(
                state.preedit,
                selectionRange: NSRange(location: nsPreedit.length, length: 0),
                replacementRange: NSRange(location: NSNotFound, length: NSNotFound)
            )
            hasMarkedText = true
            panel.show(
                header: candidateHeader(for: state),
                items: state.candidates,
                highlightedIndex: state.highlighted_index,
                page: state.page,
                totalPages: state.total_pages,
                cursorRect: cursorRect(for: client)
            )
        }
    }

    private func candidateHeader(for state: EngineState) -> String {
        let scheme = EngineService.shared.shuangpinScheme
        let raw = state.raw_input
        if scheme == XX_SHUANGPIN_FULL {
            let vHeaders: [String: String] = [
                "v":  "v · 特殊菜单 (1-9选符号, 0/(/'算式数字)",
                "v1": "v1 · 标点符号 (-=翻页)",
                "v2": "v2 · 数字序号 (-=翻页)",
                "v3": "v3 · 数学单位 (-=翻页)",
                "v4": "v4 · 日文平假名 (-=翻页)",
                "v5": "v5 · 日文片假名 (-=翻页)",
                "v6": "v6 · 希腊/拉丁 (-=翻页)",
                "v7": "v7 · 俄文字母 (-=翻页)",
                "v8": "v8 · 拼音/注音 (-=翻页)",
                "v9": "v9 · 制表符 (-=翻页)",
            ]
            if let title = vHeaders[raw] { return title }
            if raw.count >= 2, (raw.first == "v" || raw.first == "V") {
                let second = raw[raw.index(after: raw.startIndex)]
                if !second.isLetter {
                    return "\(raw) · 算式/大写/日期 (空格上屏)"
                }
            }
        }
        let lower = raw.lowercased()
        if lower.contains("@") || lower.contains("://") ||
            lower.hasPrefix("www.") || lower.hasPrefix("http:") ||
            lower.hasPrefix("https:") || lower.hasPrefix("ftp:") ||
            lower.hasPrefix("localhost:") {
            return "\(raw) · 网址/邮箱"
        }
        if scheme == XX_SHUANGPIN_SOGOU {
            return "\(raw) · 小熊双拼 (Ctrl+Shift+D切换)"
        }
        return state.preedit.isEmpty ? raw : state.preedit
    }

    private func applyCommittedAndClearMarkedText(_ committed: String?, client: IMKTextInput) {
        if let committed, !committed.isEmpty {
            client.insertText(committed, replacementRange: NSRange(location: NSNotFound, length: NSNotFound))
            hasMarkedText = false
        } else if hasMarkedText {
            client.setMarkedText(
                "",
                selectionRange: NSRange(location: 0, length: 0),
                replacementRange: NSRange(location: NSNotFound, length: NSNotFound)
            )
            hasMarkedText = false
        }
    }

    private func decodeState(_ cStr: UnsafeMutablePointer<CChar>) -> EngineState? {
        guard let data = String(cString: cStr).data(using: .utf8) else { return nil }
        return try? JSONDecoder().decode(EngineState.self, from: data)
    }

    private func cursorRect(for client: IMKTextInput) -> NSRect {
        var rect = NSRect.zero
        _ = client.attributes(forCharacterIndex: 0, lineHeightRectangle: &rect)
        if rect.origin == .zero && rect.size == .zero {
            let mouse = NSEvent.mouseLocation
            rect = NSRect(x: mouse.x, y: mouse.y, width: 1, height: 20)
        }
        return rect
    }

    private func mapEvent(_ event: NSEvent) -> (UInt32, UInt32) {
        switch event.keyCode {
        case 51: return (XX_KEY_BACKSPACE, 0)
        case 49: return (XX_KEY_SPACE, 0)
        case 36, 76: return (XX_KEY_ENTER, 0)
        case 53: return (XX_KEY_ESCAPE, 0)
        case 116: return (XX_KEY_PAGE_UP, 0)
        case 121: return (XX_KEY_PAGE_DOWN, 0)
        case 123, 126: return (XX_KEY_SELECT_PREV, 0)
        case 124, 125: return (XX_KEY_SELECT_NEXT, 0)
        default:
            if let chars = event.characters, let scalar = chars.unicodeScalars.first {
                return (XX_KEY_CHAR, scalar.value)
            }
            return (0, 0)
        }
    }
}

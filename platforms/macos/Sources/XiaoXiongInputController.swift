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

/// 进程内共享内核实例：主线程先用内置词库毫秒级启动（防止 macOS TIS 切换握手超时），后台异步加载 55 万词库后无缝切换
final class EngineService {
    static let shared = EngineService()
    static let shuangpinSchemes: [(id: UInt32, title: String)] = [
        (XX_SHUANGPIN_FULL, "全拼"),
        (XX_SHUANGPIN_XIAOHE, "小鹤双拼"),
        (XX_SHUANGPIN_ZIRANMA, "自然码双拼"),
        (XX_SHUANGPIN_MICROSOFT, "微软双拼"),
        (XX_SHUANGPIN_SOGOU, "搜狗双拼"),
    ]
    private static let shuangpinPrefKey = "shuangpin_scheme"

    private(set) var engine: OpaquePointer?
    private(set) var shuangpinScheme: UInt32 = XX_SHUANGPIN_FULL

    private init() {
        let saved = UInt32(max(0, UserDefaults.standard.integer(forKey: Self.shuangpinPrefKey)))
        shuangpinScheme = saved <= XX_SHUANGPIN_SOGOU ? saved : XX_SHUANGPIN_FULL

        engine = xx_engine_new()
        if let engine {
            xx_engine_set_shuangpin(engine, shuangpinScheme)
        }

        let userDictPath: String? = FileManager.default
            .urls(for: .applicationSupportDirectory, in: .userDomainMask)
            .first
            .map { base -> String in
                let dir = base.appendingPathComponent("XiaoXiongPinyin", isDirectory: true)
                try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
                return dir.appendingPathComponent("user_dict.tsv").path
            }

        if let engine, let userDictPath {
            userDictPath.withCString { cPath in
                _ = xx_engine_set_user_dict(engine, cPath)
            }
        }

        // 后台线程加载 full.tsv，避免阻塞 NSApplication.shared.run() 导致切换输入法超时
        if let fullDictPath = Bundle.main.path(forResource: "full", ofType: "tsv") {
            DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                guard let fullEngine = xx_engine_new() else { return }
                fullDictPath.withCString { cPath in
                    _ = xx_engine_load_dict(fullEngine, cPath)
                }
                if let userDictPath {
                    userDictPath.withCString { cPath in
                        _ = xx_engine_set_user_dict(fullEngine, cPath)
                    }
                }
                let scheme = self?.shuangpinScheme ?? XX_SHUANGPIN_FULL
                xx_engine_set_shuangpin(fullEngine, scheme)
                DispatchQueue.main.async {
                    self?.installFullEngineWhenIdle(fullEngine)
                }
            }
        }
    }

    func setShuangpinScheme(_ scheme: UInt32) {
        let valid = scheme <= XX_SHUANGPIN_SOGOU ? scheme : XX_SHUANGPIN_FULL
        shuangpinScheme = valid
        UserDefaults.standard.set(Int(valid), forKey: Self.shuangpinPrefKey)
        if let engine {
            xx_engine_set_shuangpin(engine, valid)
        }
    }

    func currentShuangpinTitle() -> String {
        Self.shuangpinSchemes.first(where: { $0.id == shuangpinScheme })?.title ?? "全拼"
    }

    private func installFullEngineWhenIdle(_ fullEngine: OpaquePointer) {
        if let old = engine, let cStr = xx_engine_state_json(old) {
            let json = String(cString: cStr)
            xx_string_free(cStr)
            if !json.contains("\"raw_input\":\"\"") {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in
                    self?.installFullEngineWhenIdle(fullEngine)
                }
                return
            }
        }
        let old = engine
        engine = fullEngine
        xx_engine_set_shuangpin(fullEngine, shuangpinScheme)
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
    private let panel = CandidatePanel()
    private var pendingShiftTap = false
    private var hasMarkedText = false

    override func recognizedEvents(_ sender: Any!) -> Int {
        let mask: NSEvent.EventTypeMask = [.keyDown, .flagsChanged]
        return Int(mask.rawValue)
    }

    override func activateServer(_ sender: Any!) {
        super.activateServer(sender)
        pendingShiftTap = false
    }

    override func deactivateServer(_ sender: Any!) {
        pendingShiftTap = false
        if let engine = EngineService.shared.engine {
            xx_engine_reset(engine)
        }
        hasMarkedText = false
        panel.hide()
        super.deactivateServer(sender)
    }

    override func commitComposition(_ sender: Any!) {
        pendingShiftTap = false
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
            applyCommittedAndClearMarkedText(state.committed_text, client: client)
        }
        panel.hide()
    }

    override func menu() -> NSMenu! {
        let m = NSMenu(title: "小熊拼音")
        let current = EngineService.shared.shuangpinScheme
        for itemInfo in EngineService.shuangpinSchemes {
            let item = NSMenuItem(
                title: itemInfo.title,
                action: #selector(selectShuangpinScheme(_:)),
                keyEquivalent: ""
            )
            item.tag = Int(itemInfo.id)
            item.state = (itemInfo.id == current) ? .on : .off
            item.target = self
            m.addItem(item)
        }
        return m
    }

    @objc private func selectShuangpinScheme(_ sender: NSMenuItem) {
        let scheme = UInt32(max(0, sender.tag))
        EngineService.shared.setShuangpinScheme(scheme)
        if let client = client() {
            let rect = cursorRect(for: client)
            panel.showToast("小熊拼音 · \(EngineService.shared.currentShuangpinTitle())", cursorRect: rect)
        }
    }

    override func handle(_ event: NSEvent!, client sender: Any!) -> Bool {
        guard let event, let engine = EngineService.shared.engine else {
            return false
        }

        // 1. 监测单按 Shift 切换中/英文
        if event.type == .flagsChanged {
            return handleFlagsChanged(event, engine: engine, client: sender)
        }

        guard event.type == .keyDown else {
            return false
        }
        pendingShiftTap = false

        // Ctrl+Shift+D 循环切换全拼/双拼方案（与 Windows 端一致）
        let relevantMods = event.modifierFlags.intersection([.command, .control, .option, .shift])
        if relevantMods == [.control, .shift],
           event.charactersIgnoringModifiers?.lowercased() == "d" {
            let next = (EngineService.shared.shuangpinScheme + 1) % 5
            EngineService.shared.setShuangpinScheme(next)
            if let client = sender as? IMKTextInput {
                let rect = cursorRect(for: client)
                panel.showToast("小熊拼音 · \(EngineService.shared.currentShuangpinTitle())", cursorRect: rect)
            }
            return true
        }

        // 忽略 Cmd / Ctrl / Option 快捷键
        let mods = event.modifierFlags.intersection([.command, .control, .option])
        if !mods.isEmpty {
            return false
        }

        // 开启 CapsLock 时直接透传大写英文
        if event.modifierFlags.contains(.capsLock) {
            return false
        }

        let (keyKind, codepoint) = mapEvent(event)
        guard keyKind != 0 else {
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
                if let client = sender as? IMKTextInput {
                    applyCommittedAndClearMarkedText(state.committed_text, client: client)
                    let rect = cursorRect(for: client)
                    panel.showModeToast(chineseMode: state.chinese_mode, cursorRect: rect)
                }
            }
            return false
        }
        pendingShiftTap = false
        return false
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

        guard let state = decodeState(cStr), state.handled else {
            return false
        }

        if let client = sender as? IMKTextInput {
            if state.preedit.isEmpty {
                applyCommittedAndClearMarkedText(state.committed_text, client: client)
                panel.hide()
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
                let rect = cursorRect(for: client)
                panel.update(state: state, cursorRect: rect)
            }
        }

        return true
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
        let jsonStr = String(cString: cStr)
        guard let data = jsonStr.data(using: .utf8) else { return nil }
        return try? JSONDecoder().decode(EngineState.self, from: data)
    }

    private func cursorRect(for client: IMKTextInput) -> NSRect {
        var rect = NSRect(x: 200, y: 400, width: 1, height: 20)
        _ = client.attributes(forCharacterIndex: 0, lineHeightRectangle: &rect)
        if rect.origin == .zero && rect.size == .zero {
            rect = NSRect(x: 200, y: 400, width: 1, height: 20)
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

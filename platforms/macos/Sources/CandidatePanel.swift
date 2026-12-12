import Cocoa

/// 不抢占目标应用输入焦点的悬浮候选窗
final class CandidatePanel: NSPanel {
    private let textField = NSTextField(labelWithAttributedString: NSAttributedString())
    private var hideToastWorkItem: DispatchWorkItem?

    init() {
        super.init(
            contentRect: NSRect(x: 0, y: 0, width: 320, height: 52),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        level = .popUpMenu
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true
        ignoresMouseEvents = true
        collectionBehavior = [.canJoinAllSpaces, .ignoresCycle, .fullScreenAuxiliary]

        let container = NSVisualEffectView()
        container.material = .popover
        container.state = .active
        container.wantsLayer = true
        container.layer?.cornerRadius = 10
        container.layer?.masksToBounds = true
        container.layer?.borderWidth = 0.5
        container.layer?.borderColor = NSColor.separatorColor.cgColor
        contentView = container

        textField.isEditable = false
        textField.isSelectable = false
        textField.drawsBackground = false
        textField.maximumNumberOfLines = 2
        textField.lineBreakMode = .byTruncatingTail
        textField.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(textField)

        NSLayoutConstraint.activate([
            textField.leadingAnchor.constraint(equalTo: container.leadingAnchor, constant: 12),
            textField.trailingAnchor.constraint(equalTo: container.trailingAnchor, constant: -12),
            textField.topAnchor.constraint(equalTo: container.topAnchor, constant: 8),
            textField.bottomAnchor.constraint(equalTo: container.bottomAnchor, constant: -8),
        ])
    }

    func update(state: EngineState, cursorRect: NSRect) {
        hideToastWorkItem?.cancel()
        hideToastWorkItem = nil

        if state.preedit.isEmpty || state.candidates.isEmpty {
            orderOut(nil)
            return
        }

        let attr = NSMutableAttributedString()

        // 第一行：预编辑拼音 + 页码
        let preeditAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 13, weight: .medium),
            .foregroundColor: NSColor.secondaryLabelColor,
        ]
        attr.append(NSAttributedString(string: state.preedit, attributes: preeditAttrs))

        if state.total_pages > 1 {
            let pageAttrs: [NSAttributedString.Key: Any] = [
                .font: NSFont.monospacedDigitSystemFont(ofSize: 11, weight: .regular),
                .foregroundColor: NSColor.tertiaryLabelColor,
            ]
            attr.append(NSAttributedString(string: "   \(state.page + 1)/\(state.total_pages)", attributes: pageAttrs))
        }
        attr.append(NSAttributedString(string: "\n"))

        // 第二行：候选词列表
        for (idx, cand) in state.candidates.enumerated() {
            if idx > 0 {
                attr.append(NSAttributedString(string: "   "))
            }
            let isSelected = idx == state.highlighted_index
            let numAttrs: [NSAttributedString.Key: Any] = [
                .font: NSFont.monospacedDigitSystemFont(ofSize: 14, weight: isSelected ? .semibold : .regular),
                .foregroundColor: isSelected ? NSColor.controlAccentColor : NSColor.secondaryLabelColor,
            ]
            let wordAttrs: [NSAttributedString.Key: Any] = [
                .font: NSFont.systemFont(ofSize: 15, weight: isSelected ? .semibold : .regular),
                .foregroundColor: isSelected ? NSColor.controlAccentColor : NSColor.labelColor,
            ]
            attr.append(NSAttributedString(string: "\(idx + 1).", attributes: numAttrs))
            attr.append(NSAttributedString(string: cand.text, attributes: wordAttrs))

            if !cand.annotation.isEmpty {
                let annoAttrs: [NSAttributedString.Key: Any] = [
                    .font: NSFont.systemFont(ofSize: 11, weight: .regular),
                    .foregroundColor: NSColor.tertiaryLabelColor,
                ]
                attr.append(NSAttributedString(string: "(\(cand.annotation))", attributes: annoAttrs))
            }
        }

        showAttributedText(attr, cursorRect: cursorRect)
    }

    /// 切换中英文时短暂提示当前模式
    func showModeToast(chineseMode: Bool, cursorRect: NSRect) {
        showToast(chineseMode ? "小熊拼音 · 中" : "小熊拼音 · 英", cursorRect: cursorRect)
    }

    func showToast(_ label: String, cursorRect: NSRect) {
        hideToastWorkItem?.cancel()
        let attrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 13, weight: .medium),
            .foregroundColor: NSColor.labelColor,
        ]
        showAttributedText(NSAttributedString(string: label, attributes: attrs), cursorRect: cursorRect)

        let item = DispatchWorkItem { [weak self] in
            self?.orderOut(nil)
        }
        hideToastWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.0, execute: item)
    }

    func hide() {
        hideToastWorkItem?.cancel()
        hideToastWorkItem = nil
        orderOut(nil)
    }

    private func showAttributedText(_ attr: NSAttributedString, cursorRect: NSRect) {
        textField.attributedStringValue = attr
        let size = textField.fittingSize
        let width = ceil(max(120, size.width + 24))
        let height = ceil(size.height + 16)

        let screen = NSScreen.screens.first(where: { $0.frame.contains(cursorRect.origin) }) ?? NSScreen.main
        let bounds = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1440, height: 900)

        var originX = cursorRect.origin.x
        var originY = cursorRect.origin.y - height - 6

        if originX + width > bounds.maxX - 8 {
            originX = bounds.maxX - width - 8
        }
        if originX < bounds.minX + 8 {
            originX = bounds.minX + 8
        }
        if originY < bounds.minY + 8 {
            // 光标靠近屏幕底部时改为显示在光标上方
            originY = cursorRect.maxY + 6
        }
        if originY + height > bounds.maxY - 8 {
            originY = bounds.maxY - height - 8
        }

        setFrame(NSRect(x: originX, y: originY, width: width, height: height), display: true)
        orderFront(nil)
    }
}

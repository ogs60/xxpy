import Cocoa

/// 候选窗自绘内容视图：支持鼠标悬停高亮、左键选词、右键切换方案、滚轮/触控板翻页与动态深浅色适配
private final class CandidateContentView: NSView {
    var onSelectCandidate: ((Int) -> Void)?
    var onRightClick: (() -> Void)?
    var onPageWheel: ((Bool) -> Void)?

    private var header: String = ""
    private var items: [EngineCandidate] = []
    private var highlightedIndex: Int = -1
    private var hoveredIndex: Int = -1
    private var page: Int = 0
    private var totalPages: Int = 1
    private var isToast: Bool = false

    private var itemRects: [NSRect] = []
    private var trackingAreaRef: NSTrackingArea?
    private var scrollAccumulator: CGFloat = 0
    private var lastWheelTimestamp: TimeInterval = 0

    private let padX: CGFloat = 12
    private let padY: CGFloat = 8
    private let lineGap: CGFloat = 4
    private let headerHeight: CGFloat = 18
    private let itemHeight: CGFloat = 24
    private let maxPanelWidth: CGFloat = 680

    private let headerFont = NSFont.systemFont(ofSize: 12.5, weight: .medium)
    private let pageFont = NSFont.monospacedDigitSystemFont(ofSize: 11, weight: .regular)
    private let numFont = NSFont.monospacedDigitSystemFont(ofSize: 13.5, weight: .regular)
    private let numSelectedFont = NSFont.monospacedDigitSystemFont(ofSize: 13.5, weight: .semibold)
    private let wordFont = NSFont.systemFont(ofSize: 15, weight: .regular)
    private let wordSelectedFont = NSFont.systemFont(ofSize: 15, weight: .semibold)
    private let annoFont = NSFont.systemFont(ofSize: 11, weight: .regular)
    private let toastFont = NSFont.systemFont(ofSize: 13.5, weight: .medium)

    override var isFlipped: Bool { true }

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool {
        return true
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let existing = trackingAreaRef {
            removeTrackingArea(existing)
        }
        let area = NSTrackingArea(
            rect: bounds,
            options: [.mouseEnteredAndExited, .mouseMoved, .activeAlways, .inVisibleRect],
            owner: self,
            userInfo: nil
        )
        addTrackingArea(area)
        trackingAreaRef = area
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        superview?.layer?.borderColor = NSColor.separatorColor.cgColor
        needsDisplay = true
    }

    func configure(
        header: String,
        items: [EngineCandidate],
        highlightedIndex: Int,
        page: Int,
        totalPages: Int,
        isToast: Bool,
        maxAvailableWidth: CGFloat
    ) -> NSSize {
        self.header = header
        self.items = items
        self.highlightedIndex = highlightedIndex
        self.hoveredIndex = -1
        self.page = page
        self.totalPages = totalPages
        self.isToast = isToast

        let limitWidth = min(maxPanelWidth, max(220, maxAvailableWidth))

        if isToast {
            let msg = items.first?.text ?? ""
            let titleW = measureText(header, font: headerFont).width
            let msgW = measureText(msg, font: toastFont).width
            let hasTitle = !header.isEmpty
            let contentW = max(titleW, msgW) + padX * 2
            let width = ceil(min(max(120, contentW), limitWidth))
            let height = ceil(padY * 2 + (hasTitle ? (headerHeight + lineGap + itemHeight) : itemHeight))
            itemRects = []
            needsDisplay = true
            return NSSize(width: width, height: height)
        }

        let headerW = measureText(header, font: headerFont).width
        let pageText = totalPages > 1 ? " (\(page + 1)/\(totalPages))" : ""
        let pageW = pageText.isEmpty ? 0 : (measureText(pageText, font: pageFont).width + 8)

        var rowW: CGFloat = 0
        for (idx, item) in items.enumerated() {
            rowW += measureCandidateWidth(index: idx, item: item, selected: idx == highlightedIndex)
            if idx + 1 < items.count {
                rowW += 8
            }
        }
        rowW += pageW

        let desiredW = max(headerW, rowW) + padX * 2
        let width = ceil(min(max(140, desiredW), limitWidth))
        let height = ceil(padY * 2 + headerHeight + lineGap + itemHeight)
        needsDisplay = true
        return NSSize(width: width, height: height)
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)

        let rightBound = bounds.width - padX

        if isToast {
            let msg = items.first?.text ?? ""
            var y = padY
            if !header.isEmpty {
                drawSingleLine(
                    header,
                    font: headerFont,
                    color: .secondaryLabelColor,
                    rect: NSRect(x: padX, y: y, width: max(0, rightBound - padX), height: headerHeight),
                    alignment: .left
                )
                y += headerHeight + lineGap
            }
            drawSingleLine(
                msg,
                font: toastFont,
                color: .labelColor,
                rect: NSRect(x: padX, y: y, width: max(0, rightBound - padX), height: itemHeight),
                alignment: .left
            )
            return
        }

        // 第一行：预编辑 / 提示标题
        drawSingleLine(
            header,
            font: headerFont,
            color: .secondaryLabelColor,
            rect: NSRect(x: padX, y: padY, width: max(0, rightBound - padX), height: headerHeight),
            alignment: .left
        )

        // 第二行：候选词 + 页码
        itemRects.removeAll(keepingCapacity: true)
        let rowY = padY + headerHeight + lineGap
        let pageText = totalPages > 1 ? "\(page + 1)/\(totalPages)" : ""
        let pageW: CGFloat = pageText.isEmpty ? 0 : (measureText(pageText, font: pageFont).width + 10)
        let itemRightLimit = max(padX, rightBound - pageW)

        var x = padX
        for (idx, item) in items.enumerated() {
            let isSelected = idx == highlightedIndex
            let isHovered = idx == hoveredIndex && !isSelected
            let segW = measureCandidateWidth(index: idx, item: item, selected: isSelected)

            if x >= itemRightLimit {
                itemRects.append(.zero)
                continue
            }

            let drawW = min(segW, itemRightLimit - x)
            let pillRect = NSRect(x: x, y: rowY, width: drawW, height: itemHeight)
            itemRects.append(pillRect)

            if isSelected {
                let path = NSBezierPath(roundedRect: pillRect, xRadius: 5, yRadius: 5)
                NSColor.controlAccentColor.setFill()
                path.fill()
            } else if isHovered {
                let path = NSBezierPath(roundedRect: pillRect, xRadius: 5, yRadius: 5)
                NSColor.labelColor.withAlphaComponent(0.09).setFill()
                path.fill()
            }

            let attr = buildCandidateAttributedString(index: idx, item: item, selected: isSelected)
            let textSize = attr.size()
            let textY = rowY + floor((itemHeight - textSize.height) / 2)
            let textRect = NSRect(x: x + 6, y: textY, width: max(0, drawW - 12), height: textSize.height)
            attr.draw(with: textRect, options: [.usesLineFragmentOrigin, .truncatesLastVisibleLine])

            x += drawW + 8
        }

        if !pageText.isEmpty {
            let pgRect = NSRect(x: itemRightLimit, y: rowY, width: max(0, rightBound - itemRightLimit), height: itemHeight)
            drawSingleLine(pageText, font: pageFont, color: .tertiaryLabelColor, rect: pgRect, alignment: .right)
        }
    }

    override func mouseMoved(with event: NSEvent) {
        guard !isToast else { return }
        let pt = convert(event.locationInWindow, from: nil)
        let nextHover = itemRects.firstIndex(where: { !$0.isEmpty && $0.contains(pt) }) ?? -1
        if nextHover != hoveredIndex {
            hoveredIndex = nextHover
            needsDisplay = true
        }
    }

    override func mouseExited(with event: NSEvent) {
        if hoveredIndex != -1 {
            hoveredIndex = -1
            needsDisplay = true
        }
    }

    override func mouseDown(with event: NSEvent) {
        guard !isToast else { return }
        let pt = convert(event.locationInWindow, from: nil)
        if let idx = itemRects.firstIndex(where: { !$0.isEmpty && $0.contains(pt) }) {
            onSelectCandidate?(idx)
        }
    }

    override func rightMouseDown(with event: NSEvent) {
        onRightClick?()
    }

    override func scrollWheel(with event: NSEvent) {
        guard !isToast else { return }
        let dy = event.scrollingDeltaY
        guard dy != 0 else { return }

        let now = event.timestamp
        if now - lastWheelTimestamp > 0.22 {
            scrollAccumulator = 0
        }
        lastWheelTimestamp = now

        if event.hasPreciseScrollingDeltas {
            // 触控板累计阈值防误触连翻
            scrollAccumulator += dy
            if abs(scrollAccumulator) >= 18 {
                let nextPage = scrollAccumulator < 0
                scrollAccumulator = 0
                onPageWheel?(nextPage)
            }
        } else {
            onPageWheel?(dy < 0)
        }
    }

    private func buildCandidateAttributedString(index: Int, item: EngineCandidate, selected: Bool) -> NSAttributedString {
        let attr = NSMutableAttributedString()
        let numColor: NSColor = selected ? .white : .secondaryLabelColor
        let wordColor: NSColor = selected ? .white : .labelColor
        let annoColor: NSColor = selected ? NSColor.white.withAlphaComponent(0.85) : .tertiaryLabelColor

        attr.append(NSAttributedString(string: "\(index + 1).", attributes: [
            .font: selected ? numSelectedFont : numFont,
            .foregroundColor: numColor,
        ]))
        attr.append(NSAttributedString(string: item.text, attributes: [
            .font: selected ? wordSelectedFont : wordFont,
            .foregroundColor: wordColor,
        ]))
        if !item.annotation.isEmpty {
            attr.append(NSAttributedString(string: "(\(item.annotation))", attributes: [
                .font: annoFont,
                .foregroundColor: annoColor,
            ]))
        }
        return attr
    }

    private func measureCandidateWidth(index: Int, item: EngineCandidate, selected: Bool) -> CGFloat {
        let attr = buildCandidateAttributedString(index: index, item: item, selected: selected)
        return ceil(attr.size().width) + 12
    }

    private func measureText(_ text: String, font: NSFont) -> NSSize {
        let s = text as NSString
        return s.size(withAttributes: [.font: font])
    }

    private func drawSingleLine(
        _ text: String,
        font: NSFont,
        color: NSColor,
        rect: NSRect,
        alignment: NSTextAlignment
    ) {
        let para = NSMutableParagraphStyle()
        para.lineBreakMode = .byTruncatingTail
        para.alignment = alignment
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font,
            .foregroundColor: color,
            .paragraphStyle: para,
        ]
        let size = (text as NSString).size(withAttributes: attrs)
        let drawY = rect.minY + floor((rect.height - size.height) / 2)
        let drawRect = NSRect(x: rect.minX, y: drawY, width: rect.width, height: size.height)
        (text as NSString).draw(with: drawRect, options: [.usesLineFragmentOrigin, .truncatesLastVisibleLine], attributes: attrs)
    }
}

/// 不抢占目标应用输入焦点的悬浮候选窗
final class CandidatePanel: NSPanel {
    static let shared = CandidatePanel()

    private let effectView = NSVisualEffectView()
    private let content = CandidateContentView()
    private var hideToastWorkItem: DispatchWorkItem?

    var onSelectCandidate: ((Int) -> Void)? {
        get { content.onSelectCandidate }
        set { content.onSelectCandidate = newValue }
    }

    var onRightClick: (() -> Void)? {
        get { content.onRightClick }
        set { content.onRightClick = newValue }
    }

    var onPageWheel: ((Bool) -> Void)? {
        get { content.onPageWheel }
        set { content.onPageWheel = newValue }
    }

    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }

    init() {
        super.init(
            contentRect: NSRect(x: 0, y: 0, width: 320, height: 56),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        level = .popUpMenu
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true
        ignoresMouseEvents = false
        acceptsMouseMovedEvents = true
        hidesOnDeactivate = false
        collectionBehavior = [.canJoinAllSpaces, .ignoresCycle, .fullScreenAuxiliary]

        effectView.material = .popover
        effectView.state = .active
        effectView.wantsLayer = true
        effectView.layer?.cornerRadius = 10
        effectView.layer?.masksToBounds = true
        effectView.layer?.borderWidth = 0.5
        effectView.layer?.borderColor = NSColor.separatorColor.cgColor
        contentView = effectView

        content.autoresizingMask = [.width, .height]
        content.frame = effectView.bounds
        effectView.addSubview(content)
    }

    func show(
        header: String,
        items: [EngineCandidate],
        highlightedIndex: Int,
        page: Int,
        totalPages: Int,
        cursorRect: NSRect
    ) {
        hideToastWorkItem?.cancel()
        hideToastWorkItem = nil

        guard !items.isEmpty else {
            orderOut(nil)
            return
        }

        let bounds = screenVisibleBounds(for: cursorRect)
        let size = content.configure(
            header: header,
            items: items,
            highlightedIndex: highlightedIndex,
            page: page,
            totalPages: totalPages,
            isToast: false,
            maxAvailableWidth: bounds.width - 24
        )
        positionAndShow(size: size, cursorRect: cursorRect, visibleBounds: bounds)
    }

    func showModeToast(chineseMode: Bool, cursorRect: NSRect) {
        showToast(title: "", message: chineseMode ? "小熊拼音 · 中" : "小熊拼音 · 英", cursorRect: cursorRect)
    }

    func showToast(title: String = "", message: String, cursorRect: NSRect) {
        hideToastWorkItem?.cancel()
        let bounds = screenVisibleBounds(for: cursorRect)
        let toastItem = EngineCandidate(text: message, pinyin: "", annotation: "")
        let size = content.configure(
            header: title,
            items: [toastItem],
            highlightedIndex: -1,
            page: 0,
            totalPages: 1,
            isToast: true,
            maxAvailableWidth: bounds.width - 24
        )
        positionAndShow(size: size, cursorRect: cursorRect, visibleBounds: bounds)

        let item = DispatchWorkItem { [weak self] in
            self?.orderOut(nil)
        }
        hideToastWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.1, execute: item)
    }

    func hide() {
        hideToastWorkItem?.cancel()
        hideToastWorkItem = nil
        orderOut(nil)
    }

    private func screenVisibleBounds(for cursorRect: NSRect) -> NSRect {
        let screen = NSScreen.screens.first(where: { $0.frame.contains(cursorRect.origin) })
            ?? NSScreen.screens.first(where: { $0.frame.contains(NSEvent.mouseLocation) })
            ?? NSScreen.main
        return screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1440, height: 900)
    }

    private func positionAndShow(size: NSSize, cursorRect: NSRect, visibleBounds: NSRect) {
        var originX = cursorRect.origin.x
        var originY = cursorRect.origin.y - size.height - 6

        if originX + size.width > visibleBounds.maxX - 8 {
            originX = visibleBounds.maxX - size.width - 8
        }
        if originX < visibleBounds.minX + 8 {
            originX = visibleBounds.minX + 8
        }
        if originY < visibleBounds.minY + 8 {
            originY = cursorRect.maxY + 6
        }
        if originY + size.height > visibleBounds.maxY - 8 {
            originY = visibleBounds.maxY - size.height - 8
        }

        effectView.layer?.borderColor = NSColor.separatorColor.cgColor
        setFrame(NSRect(x: originX, y: originY, width: size.width, height: size.height), display: true)
        content.frame = effectView.bounds
        orderFront(nil)
    }
}

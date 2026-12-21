import AppKit

// Native AppKit, drawn from the pinned Windows vrmonitor_common.qss QMenu
// rules. No NSMenu, NSPopover, native menu material or vibrancy.
struct SteamMenuEntry {
    let title: String?
    let action: (() -> Void)?
    init(_ title: String, action: (() -> Void)? = nil) {
        self.title = title; self.action = action
    }
    private init() { title = nil; action = nil }
    static var separator: Self { Self() }
}
private func rgb(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> NSColor {
    NSColor(srgbRed:r/255,green:g/255,blue:b/255,alpha:a)
}
private final class MenuPanel: NSPanel {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }
}
private final class MenuSurface: NSView {
    override var isFlipped: Bool { true }
    override func draw(_ dirtyRect: NSRect) {
        guard let ctx = NSGraphicsContext.current?.cgContext else { return }
        let colors = [rgb(56,60,68).cgColor,rgb(41,45,51).cgColor] as CFArray
        if let gradient = CGGradient(colorsSpace:CGColorSpace(name:CGColorSpace.sRGB),colors:colors,locations:[0,1]) {
            ctx.drawLinearGradient(gradient,start:CGPoint(x:0,y:0),end:CGPoint(x:0,y:bounds.height),options:[])
        }
        rgb(0,0,0,10.0/255).setStroke()
        NSBezierPath(rect:bounds.insetBy(dx:0.5,dy:0.5)).stroke()
    }
}
private final class MenuSeparator: NSView {
    override func draw(_ dirtyRect: NSRect) { rgb(60,60,60).setFill(); bounds.fill() }
}
final class WindowsMenuRow: NSButton {
    static let face = NSFont(name:"Arial",size:12) ?? NSFont.systemFont(ofSize:12)
    var selected = false { didSet { needsDisplay = true } }
    var onHover: (() -> Void)?
    private var tracking: NSTrackingArea?
    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { false }
    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let tracking { removeTrackingArea(tracking) }
        let t = NSTrackingArea(rect:bounds,options:[.mouseEnteredAndExited,.activeAlways,.inVisibleRect],owner:self,userInfo:nil)
        tracking=t;addTrackingArea(t)
    }
    override func mouseEntered(with event: NSEvent) { onHover?() }
    override func mouseExited(with event: NSEvent) { selected=false }
    override func draw(_ dirtyRect: NSRect) {
        if selected && isEnabled {
            rgb(100,100,100,75.0/255).setFill();bounds.fill()
        }
        let color = !isEnabled ? rgb(120,120,120) : selected ? rgb(240,240,240) : rgb(179,179,179)
        let attributes: [NSAttributedString.Key:Any] = [.font:Self.face,.foregroundColor:color]
        let label=title as NSString
        let size=label.size(withAttributes:attributes)
        label.draw(at:NSPoint(x:27,y:floor((bounds.height-size.height)/2)),withAttributes:attributes)
    }
}

final class WindowsMenu: NSObject {
    private var panel: MenuPanel?
    private weak var anchor: NSView?
    private weak var parent: NSWindow?
    private var localMonitor: Any?
    private var globalMonitor: Any?
    private var observers: [NSObjectProtocol] = []
    private var entries: [SteamMenuEntry] = []
    private(set) var rows: [WindowsMenuRow] = []
    private var focused: Int?
    var isOpen: Bool { panel != nil }
    var content: NSView? { panel?.contentView }
    var frame: NSRect? { panel?.frame }
    private var rowHeight: CGFloat { ceil(WindowsMenuRow.face.ascender-WindowsMenuRow.face.descender+WindowsMenuRow.face.leading)+12 }
    func present(anchor: NSView, entries: [SteamMenuEntry]) {
        precondition(Thread.isMainThread)
        dismiss()
        guard let parent=anchor.window, let screen=parent.screen ?? NSScreen.main,
              !entries.isEmpty else { return }
        self.anchor=anchor;self.parent=parent;self.entries=entries
        let fontAttrs: [NSAttributedString.Key:Any] = [.font:WindowsMenuRow.face]
        let textWidth=entries.compactMap(\.title).map{($0 as NSString).size(withAttributes:fontAttrs).width}.max() ?? 0
        let width=ceil(textWidth)+65
        let height=entries.reduce(CGFloat(2)){$0+($1.title == nil ? 1 : rowHeight)}
        let visible=screen.visibleFrame
        let anchorRect=parent.convertToScreen(anchor.convert(anchor.bounds,to:nil))
        let x=max(visible.minX,min(anchorRect.minX,visible.maxX-width))
        // Windows-style dropdown starts immediately below the hamburger,
        // or opens upwards if the bottom edge of the screen would clip it.
        let proposedY=anchorRect.minY-2-height
        let y=max(visible.minY,min(proposedY >= visible.minY ? proposedY : anchorRect.maxY+2,visible.maxY-height))
        let frame=NSRect(x:x,y:y,width:width,height:height)
        let surface=MenuSurface(frame:NSRect(origin:.zero,size:frame.size))
        var top: CGFloat=1
        for (i,entry) in entries.enumerated() {
            if let title=entry.title {
                let b=WindowsMenuRow(frame:NSRect(x:1,y:top,width:width-2,height:rowHeight))
                b.title=title;b.tag=i;b.isBordered=false;b.setButtonType(.momentaryPushIn)
                b.isEnabled=entry.action != nil;b.target=self;b.action=#selector(choose(_:))
                b.setAccessibilityLabel(title)
                b.onHover={ [weak self] in self?.highlight(i) }
                rows.append(b);surface.addSubview(b);top += rowHeight
            } else {
                surface.addSubview(MenuSeparator(frame:NSRect(x:1,y:top,width:width-2,height:1)));top += 1
            }
        }
        let p=MenuPanel(contentRect:frame,styleMask:[.borderless],backing:.buffered,defer:false)
        p.contentView=surface;p.isOpaque=true;p.backgroundColor=rgb(41,45,51)
        p.hasShadow=true;p.hidesOnDeactivate=true;p.isReleasedWhenClosed=false
        p.isMovable=false;p.isMovableByWindowBackground=false;p.level=parent.level
        p.acceptsMouseMovedEvents=true;p.animationBehavior = .none
        panel=p;parent.addChildWindow(p,ordered:.above);p.makeKeyAndOrderFront(nil)
        let mask: NSEvent.EventTypeMask=[.leftMouseDown,.rightMouseDown,.otherMouseDown,.keyDown]
        localMonitor=NSEvent.addLocalMonitorForEvents(matching:mask){ [weak self] event in
            guard let self,let panel=self.panel else { return event }
            if event.type == .keyDown {
                if self.handleKey(event.keyCode) { return nil }
                return event
            }
            if event.window != panel {
                if let anchor=self.anchor,event.window == anchor.window,
                   anchor.bounds.contains(anchor.convert(event.locationInWindow,from:nil)) { return event }
                self.dismiss()
            }
            return event
        }
        globalMonitor=NSEvent.addGlobalMonitorForEvents(matching:[.leftMouseDown,.rightMouseDown,.otherMouseDown]){[weak self] _ in
            DispatchQueue.main.async{self?.dismiss()}
        }
        let center=NotificationCenter.default
        for name in [NSWindow.willCloseNotification,NSWindow.didMoveNotification,NSWindow.didMiniaturizeNotification] {
            observers.append(center.addObserver(forName:name,object:parent,queue:.main){[weak self] _ in self?.dismiss()})
        }
        observers.append(center.addObserver(forName:NSApplication.didResignActiveNotification,object:NSApp,queue:.main){[weak self] _ in self?.dismiss()})
    }
    private func highlight(_ index:Int?) {
        focused=index.flatMap{ i in entries.indices.contains(i) && entries[i].action != nil ? i : nil }
        for row in rows {row.selected = row.tag == focused}
    }
    @discardableResult func handleKey(_ key:UInt16)->Bool {
        guard isOpen else{return false}
        if key==53 {dismiss();return true}
        let available=entries.indices.filter{entries[$0].action != nil}
        if key==125 || key==126 {
            if let focused,let i=available.firstIndex(of:focused),!available.isEmpty {
                highlight(available[(i+(key==125 ? 1 : available.count-1))%available.count])
            }else{highlight(key==125 ? available.first : available.last)}
            return true
        }
        if key==36 || key==76 || key==49 {
            if let focused {activate(focused)}
            return true
        }
        return false
    }
    @objc private func choose(_ sender:WindowsMenuRow) { activate(sender.tag) }
    private func activate(_ index:Int) {
        guard isOpen,entries.indices.contains(index),let action=entries[index].action else { return }
        dismiss();action()
    }
    func dismiss() {
        guard let p=panel else{return}
        panel=nil
        if let localMonitor{NSEvent.removeMonitor(localMonitor)};localMonitor=nil
        if let globalMonitor{NSEvent.removeMonitor(globalMonitor)};globalMonitor=nil
        for observer in observers{NotificationCenter.default.removeObserver(observer)}
        observers.removeAll()
        parent?.removeChildWindow(p);p.orderOut(nil)
        rows.removeAll();entries.removeAll();focused=nil;anchor=nil;parent=nil
    }
    deinit {dismiss()}
}

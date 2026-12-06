import AppKit

/// The menu bar described in Apple's Human Interface Guidelines:
/// app, File, Edit, View, then Window. Quit is the app menu's ⌘Q item
/// and uses `terminate:`, the same action as the system Quit command.
enum MainMenu {
    static let appName = "桌伴副屏"
    static let showSettings = Selector(("showSettings:"))
    static let checkForUpdates = Selector(("checkForUpdates:"))

    static func install() {
        let app = appMenu()
        let file = menu("文件", items: [
            item("关闭", #selector(NSWindow.performClose(_:)), "w"),
        ])
        let edit = menu("编辑", items: editItems())
        let view = menu("显示", items: [
            item("进入全屏幕", #selector(NSWindow.toggleFullScreen(_:)), "f", [.command, .control]),
        ])
        let window = windowMenu()

        let main = NSMenu()
        main.addItem(submenu: app, title: appName)
        main.addItem(submenu: file, title: "文件")
        main.addItem(submenu: edit, title: "编辑")
        main.addItem(submenu: view, title: "显示")
        main.addItem(submenu: window, title: "窗口")

        NSApp.servicesMenu = app.item(withTitle: "服务")?.submenu
        NSApp.windowsMenu = window
        NSApp.mainMenu = main
    }

    private static func appMenu() -> NSMenu {
        let services = NSMenu(title: "服务")
        let hideOthers = item(
            "隐藏其他",
            #selector(NSApplication.hideOtherApplications(_:)),
            "h",
            [.command, .option]
        )
        return menu(appName, items: [
            item("关于 \(appName)", #selector(NSApplication.orderFrontStandardAboutPanel(_:)), ""),
            .separator(),
            item("设置…", showSettings, ","),
            item("检查更新…", checkForUpdates, ""),
            .separator(),
            item("服务", nil, "", submenu: services),
            .separator(),
            item("隐藏 \(appName)", #selector(NSApplication.hide(_:)), "h"),
            hideOthers,
            item("显示全部", #selector(NSApplication.unhideAllApplications(_:)), ""),
            .separator(),
            item("退出 \(appName)", #selector(NSApplication.terminate(_:)), "q"),
        ])
    }

    private static func editItems() -> [NSMenuItem] {
        let redo = item("重做", Selector(("redo:")), "z", [.command, .shift])
        return [
            item("撤销", Selector(("undo:")), "z"),
            redo,
            .separator(),
            item("剪切", #selector(NSText.cut(_:)), "x"),
            item("拷贝", #selector(NSText.copy(_:)), "c"),
            item("粘贴", #selector(NSText.paste(_:)), "v"),
            item("删除", #selector(NSText.delete(_:)), ""),
            item("全选", #selector(NSText.selectAll(_:)), "a"),
            .separator(),
            item("开始听写", Selector(("startDictation:")), ""),
            item("表情与符号", #selector(NSApplication.orderFrontCharacterPalette(_:)), " ", [.command, .control]),
        ]
    }

    private static func windowMenu() -> NSMenu {
        menu("窗口", items: [
            item("最小化", #selector(NSWindow.miniaturize(_:)), "m"),
            item("缩放", #selector(NSWindow.zoom(_:)), ""),
            .separator(),
            item("前置全部窗口", #selector(NSApplication.arrangeInFront(_:)), ""),
        ])
    }

    private static func menu(_ title: String, items: [NSMenuItem]) -> NSMenu {
        let menu = NSMenu(title: title)
        items.forEach { menu.addItem($0) }
        return menu
    }

    private static func item(
        _ title: String,
        _ action: Selector?,
        _ key: String,
        _ modifiers: NSEvent.ModifierFlags = .command,
        submenu: NSMenu? = nil
    ) -> NSMenuItem {
        let item = NSMenuItem(title: title, action: action, keyEquivalent: key)
        if !key.isEmpty {
            item.keyEquivalentModifierMask = modifiers
        }
        item.submenu = submenu
        return item
    }
}

private extension NSMenu {
    func addItem(submenu: NSMenu, title: String) {
        let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        item.submenu = submenu
        addItem(item)
    }
}

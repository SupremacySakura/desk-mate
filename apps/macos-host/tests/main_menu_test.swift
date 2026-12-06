import AppKit

@main
struct MainMenuTests {
    static func main() {
        _ = NSApplication.shared
        MainMenu.install()

        guard let main = NSApp.mainMenu else {
            fail("the app must install a main menu")
        }
        let titles = main.items.map(\.title)
        expect(titles == ["桌伴副屏", "文件", "编辑", "显示", "窗口"], "menu bar order follows the menu bar guideline")

        guard let app = main.item(withTitle: "桌伴副屏")?.submenu else {
            fail("the application menu is missing")
        }
        expect(
            app.items.map(\.title) == [
                "关于 桌伴副屏", "",
                "设置…", "检查更新…", "",
                "服务", "",
                "隐藏 桌伴副屏", "隐藏其他", "显示全部", "",
                "退出 桌伴副屏",
            ],
            "the application menu lists About, Settings, Services, Hide, and Quit"
        )

        let quit = app.item(withTitle: "退出 桌伴副屏")
        expect(quit?.action == #selector(NSApplication.terminate(_:)), "Quit uses the standard terminate action")
        expect(quit?.keyEquivalent == "q", "Quit's shortcut is Command-Q")
        expect(quit?.keyEquivalentModifierMask == .command, "Quit does not add other modifiers")

        let settings = app.item(withTitle: "设置…")
        expect(settings?.action == MainMenu.showSettings, "Settings opens the app settings")
        expect(settings?.keyEquivalent == ",", "Settings uses Command-Comma")

        expect(app.item(withTitle: "隐藏 桌伴副屏")?.keyEquivalent == "h", "Hide uses Command-H")
        let hideOthers = app.item(withTitle: "隐藏其他")
        expect(hideOthers?.keyEquivalent == "h", "Hide Others uses the H key")
        expect(
            hideOthers?.keyEquivalentModifierMask == [.command, .option],
            "Hide Others uses Option-Command-H"
        )
        expect(NSApp.servicesMenu === app.item(withTitle: "服务")?.submenu, "Services uses the system services menu")

        expect(main.item(withTitle: "文件")?.submenu?.item(withTitle: "关闭")?.keyEquivalent == "w", "Close uses Command-W")
        let edit = main.item(withTitle: "编辑")?.submenu
        expect(edit?.item(withTitle: "拷贝")?.keyEquivalent == "c", "Copy uses Command-C")
        expect(edit?.item(withTitle: "粘贴")?.keyEquivalent == "v", "Paste uses Command-V")
        expect(edit?.item(withTitle: "全选")?.keyEquivalent == "a", "Select All uses Command-A")

        let fullScreen = main.item(withTitle: "显示")?.submenu?.item(withTitle: "进入全屏幕")
        expect(fullScreen?.keyEquivalent == "f", "Enter Full Screen uses the F key")
        expect(
            fullScreen?.keyEquivalentModifierMask == [.command, .control],
            "Enter Full Screen uses Control-Command-F"
        )
        expect(NSApp.windowsMenu === main.item(withTitle: "窗口")?.submenu, "Window menu receives the open-window list")
        expect(
            NSApp.windowsMenu?.item(withTitle: "最小化")?.keyEquivalent == "m",
            "Minimize uses Command-M"
        )

        print("PASS main menu")
    }

    private static func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
        guard condition() else { fail(message) }
    }

    private static func fail(_ message: String) -> Never {
        FileHandle.standardError.write(Data("FAIL: \(message)\n".utf8))
        exit(1)
    }
}

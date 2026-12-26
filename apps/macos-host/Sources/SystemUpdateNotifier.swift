import AppKit
import Foundation
import UserNotifications

final class SystemUpdateNotifier: NSObject, UNUserNotificationCenterDelegate {
    private static let categoryID = "dev.deskmate.host.update"
    var onOpenUpdate: (() -> Void)?
    private var configured = false

    static var canUseUserNotifications: Bool {
        Bundle.main.bundleURL.pathExtension == "app" &&
            Bundle.main.bundleIdentifier != nil
    }

    func configureIfAvailable() {
        guard Self.canUseUserNotifications, !configured else { return }
        configured = true
        let center = UNUserNotificationCenter.current()
        center.delegate = self
    }

    func postNewVersionNotification(
        version: String, notes: String, completion: @escaping (Bool) -> Void
    ) {
        guard Self.canUseUserNotifications else {
            completion(false)
            return
        }
        configureIfAvailable()
        let center = UNUserNotificationCenter.current()
        center.getNotificationSettings { settings in
            let send = {
                let content = UNMutableNotificationContent()
                content.title = "桌伴副屏有新版本 v\(version)"
                let trimmedNotes = notes.trimmingCharacters(in: .whitespacesAndNewlines)
                content.body = trimmedNotes.isEmpty
                    ? "点击查看更新内容并一键升级。"
                    : String(trimmedNotes.prefix(120))
                content.categoryIdentifier = Self.categoryID
                content.sound = .default
                let request = UNNotificationRequest(
                    identifier: "deskmate-update-\(version)",
                    content: content,
                    trigger: nil
                )
                center.add(request) { error in
                    completion(error == nil)
                    if let error {
                        NSLog("DeskMate: failed to post update notification: %@", error.localizedDescription)
                    }
                }
            }
            switch settings.authorizationStatus {
            case .authorized, .provisional, .ephemeral:
                send()
            case .notDetermined:
                center.requestAuthorization(options: [.alert, .sound]) { granted, _ in
                    if granted {
                        send()
                    } else {
                        completion(false)
                    }
                }
            case .denied:
                completion(false)
            @unknown default:
                completion(false)
            }
        }
    }

    func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        willPresent notification: UNNotification,
        withCompletionHandler completionHandler: @escaping (UNNotificationPresentationOptions) -> Void
    ) {
        completionHandler([.banner, .sound])
    }

    func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        didReceive response: UNNotificationResponse,
        withCompletionHandler completionHandler: @escaping () -> Void
    ) {
        if response.notification.request.content.categoryIdentifier == Self.categoryID {
            DispatchQueue.main.async { [weak self] in
                self?.onOpenUpdate?()
            }
        }
        completionHandler()
    }
}

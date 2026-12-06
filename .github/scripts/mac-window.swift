import Cocoa
let pid = Int(CommandLine.arguments[1])!
for _ in 0..<60 {
    let windows = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] ?? []
    if let window = windows.first(where: { ($0[kCGWindowOwnerPID as String] as? Int) == pid && ($0[kCGWindowLayer as String] as? Int) == 0 }),
       let id = window[kCGWindowNumber as String] as? Int {
        Thread.sleep(forTimeInterval: 1)
        print(id)
        exit(0)
    }
    Thread.sleep(forTimeInterval: 0.5)
}
exit(1)

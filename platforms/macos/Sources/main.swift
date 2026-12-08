import Cocoa
import InputMethodKit

let mainBundle = Bundle.main
let identifier = mainBundle.bundleIdentifier ?? "com.xiaoxiong.inputmethod.pinyin"
let connectionName = (mainBundle.infoDictionary?["InputMethodConnectionName"] as? String)
    ?? "\(identifier)_Connection"

guard let server = IMKServer(name: connectionName, bundleIdentifier: identifier) else {
    NSLog("XiaoXiongPinyin: 无法初始化 IMKServer (%@)", connectionName)
    exit(1)
}

// 立即触发异步加载词库，同时不阻塞主事件循环启动
DispatchQueue.main.async {
    _ = EngineService.shared
}

_ = server
NSApplication.shared.run()

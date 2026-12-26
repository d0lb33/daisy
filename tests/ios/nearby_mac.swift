// The Mac's side of the test in nearby.sh. pair <port> [no] | send <port> <kind> <file> <game> [stop after bytes] | wrong <port> | raw <port> <json>… | send-all <port> <file> <title> [seconds a stop comes after]
// watch <port> <seconds>: follows the log, says what it is, and keeps its place in $TRANSPLANT_LOGS
import Foundation
import Network

@main struct Main {
    @MainActor static func main() async {
        let a = CommandLine.arguments, to = NWEndpoint.hostPort(host: "127.0.0.1", port: NWEndpoint.Port(a[2])!)
        let id = "test-mac"
        do {
            switch a[1] {
            case "pair":
                let w = Wire(to, Wire.parameters())
                try await w.open()
                let d = try await Pair.with(w, id: id, name: "Test Mac") { print("number \($0)"); return a.count < 4 }
                try Device.keep([d]); print("paired \(d.name)")
            case "send", "wrong":
                var d = Device.kept()[0]
                if a[1] == "wrong" { d.key[0] ^= 1 }
                let w = Wire(to, Wire.parameters(d, mac: id))
                try await w.open()
                try await w.send(["v": 1, "id": id, "name": "Test Mac"])
                _ = try await w.message()
                if a[1] == "wrong" { print("got in"); exit(1) }
                let p = Parcel(kind: .init(rawValue: a[3])!, file: URL(fileURLWithPath: a[4]), game: a[5], version: "")
                let stop = a.count > 6 ? Int64(a[6])! : .max, began = Date()
                var from: Int64 = -1
                try await Delivery.send(p, digest: try Delivery.digest(p.file) { false }, over: w) { at in
                    if from < 0, let at { from = at; print("from \(at)") }
                    if let at, at >= stop { print("stopped at \(at)"); exit(0) }
                }
                print("sent in \(Date().timeIntervalSince(began))")
            case "send-all":           // as the app does, with its tries
                let u = URL(fileURLWithPath: a[3])
                await Nearby.shared.send([Parcel(kind: u.pathExtension == "ipa" ? .app : .files, file: u, game: "test.game", version: "")], title: a[4], to: Device.kept()[0], at: to)
                print("ended \(Nearby.shared.job.map { "\($0.phase)" } ?? "none") build \(Nearby.shared.builds)")
            case "watch":
                let l = DeviceLog(Device.kept()[0], Nearby.shared)
                l.follow(true, at: to)
                for _ in 0..<Int(Double(a[3])! * 10) {
                    try await Task.sleep(for: .milliseconds(100))
                    if let go = ProcessInfo.processInfo.environment["WATCH_TO"], let p = (try? String(contentsOfFile: go, encoding: .utf8)).flatMap({ NWEndpoint.Port($0.trimmingCharacters(in: .whitespacesAndNewlines)) }), p.rawValue != UInt16(a[2]), l.state == .away {
                        l.follow(false); try await Task.sleep(for: .milliseconds(300)); l.follow(true, at: .hostPort(host: "127.0.0.1", port: p))
                    }
                }
                print("state \(l.state)"); l.lines.forEach { print("line \($0)") }
            case "raw":
                let w = Wire(to, Wire.parameters(Device.kept()[0], mac: id))
                try await w.open()
                try await w.send(["v": 1, "id": id, "name": "Test Mac"])
                _ = try await w.message()
                try await w.send(JSONSerialization.jsonObject(with: Data(a[3].utf8)) as! [String: Any])
                print("answer \(try await w.message())")
            default: exit(2)
            }
        } catch { print("error: \(error.localizedDescription)"); exit(3) }
        exit(0)
    }
}

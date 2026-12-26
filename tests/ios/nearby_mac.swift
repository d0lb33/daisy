// The Mac's side of the test in nearby.sh. pair <port> [no] | send <port> <kind> <file> <game> [stop after bytes] | wrong <port> | raw <port> <json>…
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

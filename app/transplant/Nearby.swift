// Sends games, and Transplant itself, to an iPhone or iPad over the air, and reads its log. ios/Nearby.h says how the two find, pair with and talk to each
// other. Nothing here needs the rest of the app: tests/ios/nearby.sh runs it against the device's code.
import CryptoKit
import Foundation
import Network
import Observation

/// A device this Mac is paired with. The key lets this Mac add games to it, and nothing else.
struct Device: Codable, Identifiable, Hashable {
    var id: String, name: String, model: String, key: Data

    /// Only this account can read the file. The keychain would ask for a password after every build of an app without a team.
    private static let file: URL = {
        if let test = ProcessInfo.processInfo.environment["TRANSPLANT_DEVICES"] { return URL(fileURLWithPath: test) }
        return URL.applicationSupportDirectory.appending(path: "Transplant/Paired Devices.plist")
    }()
    static func kept() -> [Device] { (try? Data(contentsOf: file)).flatMap { try? PropertyListDecoder().decode([Device].self, from: $0) } ?? [] }
    static func keep(_ all: [Device]) throws {
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        let new = file.appendingPathExtension("new")
        try? FileManager.default.removeItem(at: new)
        guard FileManager.default.createFile(atPath: new.path, contents: try PropertyListEncoder().encode(all), attributes: [.posixPermissions: 0o600]),
              rename(new.path, file.path) == 0 else { throw NearbyError.said("The pairing could not be saved on this Mac") }
        var out = file, values = URLResourceValues()
        values.isExcludedFromBackup = true
        try? out.setResourceValues(values)
    }
}

/// One file to send.
struct Parcel { enum Kind: String { case game, files, app }; var kind: Kind, file: URL, game: String, version: String }

enum NearbyError: LocalizedError {
    case lost               // worth another try
    case strange            // the device does not take this Mac's key
    case said(String)
    var errorDescription: String? {
        switch self {
        case .lost: "The connection was lost. Keep Transplant open on the device and send again. It goes on where it stopped"
        case .strange: "The device no longer knows this Mac. Forget it here and pair again"
        case .said(let why): why
        }
    }
}

/// A connection that carries messages: a length, then a JSON object.
final class Wire: @unchecked Sendable {
    private let c: NWConnection, queue = DispatchQueue(label: "transplant.nearby")

    static func parameters(_ device: Device? = nil, mac: String = "") -> NWParameters {
        let tcp = NWProtocolTCP.Options()
        tcp.enableKeepalive = true; tcp.keepaliveIdle = 10; tcp.keepaliveInterval = 5; tcp.keepaliveCount = 4; tcp.connectionTimeout = 15
        var tls: NWProtocolTLS.Options?
        if let device {
            let o = NWProtocolTLS.Options(), s = o.securityProtocolOptions
            func raw(_ d: Data) -> __DispatchData { d.withUnsafeBytes { DispatchData(bytes: $0) } as __DispatchData }
            sec_protocol_options_add_pre_shared_key(s, raw(device.key), raw(Data(mac.utf8)))
            sec_protocol_options_append_tls_ciphersuite(s, tls_ciphersuite_t(rawValue: UInt16(TLS_PSK_WITH_AES_128_GCM_SHA256))!)
            sec_protocol_options_set_min_tls_protocol_version(s, .TLSv12)
            tls = o
        }
        let p = NWParameters(tls: tls, tcp: tcp)
        p.includePeerToPeer = true
        return p
    }

    init(_ to: NWEndpoint, _ with: NWParameters) { c = NWConnection(to: to, using: with) }
    func close() { c.cancel() }

    func open() async throws {
        try await withCheckedThrowingContinuation { (done: CheckedContinuation<Void, Error>) in
            nonisolated(unsafe) var over = false        // the queue's own
            @Sendable func end(_ e: Error?) {
                if over { return }
                over = true
                if let e { c.cancel(); done.resume(throwing: e) } else { done.resume() }
            }
            c.stateUpdateHandler = { state in
                switch state {
                case .ready: end(nil)
                case .failed(let e), .waiting(let e): if case .tls = e { end(NearbyError.strange) } else if case .failed = state { end(NearbyError.lost) }
                case .cancelled: end(NearbyError.lost)
                default: break
                }
            }
            queue.asyncAfter(deadline: .now() + 20) { end(NearbyError.lost) }
            c.start(queue: queue)
        }
    }
    func send(_ data: Data) async throws {
        try await withCheckedThrowingContinuation { (done: CheckedContinuation<Void, Error>) in
            c.send(content: data, completion: .contentProcessed { e in if e == nil { done.resume() } else { done.resume(throwing: NearbyError.lost) } })
        }
    }
    func send(_ message: [String: Any]) async throws {
        let json = try JSONSerialization.data(withJSONObject: message)
        try await send(withUnsafeBytes(of: UInt32(json.count).bigEndian) { Data($0) } + json)
    }
    private func bytes(_ n: Int) async throws -> Data {
        try await withCheckedThrowingContinuation { done in
            c.receive(minimumIncompleteLength: n, maximumLength: n) { data, _, _, _ in
                if let data, data.count == n { done.resume(returning: data) } else { done.resume(throwing: NearbyError.lost) }
            }
        }
    }
    /// The next message. One that says what went wrong is thrown.
    func message() async throws -> [String: Any] {
        let n = try await bytes(4).reduce(0) { $0 << 8 | Int($1) }
        guard n > 0, n <= 256 << 10, let m = try JSONSerialization.jsonObject(with: try await bytes(n)) as? [String: Any] else { throw NearbyError.lost }
        if let why = m["error"] as? String { throw NearbyError.said(String(why.prefix(400))) }
        return m
    }
}

enum Pair {
    static func sha(_ parts: [Data]) -> Data {
        var h = SHA256()
        for p in parts { withUnsafeBytes(of: UInt32(p.count).bigEndian) { h.update(bufferPointer: $0) }; h.update(data: p) }
        return Data(h.finalize())
    }
    static func mac(_ key: Data, _ text: String) -> Data { mac(key, Data(text.utf8)) }
    static func mac(_ key: Data, _ d: Data) -> Data { Data(HMAC<SHA256>.authenticationCode(for: d, using: SymmetricKey(data: key))) }
    static func number(_ root: Data) -> String {
        String(format: "%06llu", mac(root, "number").prefix(8).reduce(UInt64(0)) { $0 << 8 | UInt64($1) } % 1_000_000)
    }

    /// Pairs over an open plain connection. ask shows the number and says whether the device's is the same.
    static func with(_ wire: Wire, id: String, name: String, ask: @escaping (String) async -> Bool, agreed: () -> Void = {}) async throws -> Device {
        let mine = P256.KeyAgreement.PrivateKey(), key = mine.publicKey.x963Representation
        let nonce = Data((0..<32).map { _ in UInt8.random(in: .min ... .max) })
        try await wire.send(["v": 1, "id": id, "name": name, "commit": sha([key, nonce]).base64EncodedString()])
        let m = try await wire.message()
        func data(_ k: String, _ n: Int) -> Data? { (m[k] as? String).flatMap { Data(base64Encoded: $0) }.flatMap { $0.count == n ? $0 : nil } }
        guard let its = m["id"] as? String, let called = m["name"] as? String, let theirs = data("key", 65), let n = data("nonce", 32),
              let other = try? P256.KeyAgreement.PublicKey(x963Representation: theirs) else { throw NearbyError.said("The device answered in a way this version does not know. Update Transplant on both") }
        try await wire.send(["key": key.base64EncodedString(), "nonce": nonce.base64EncodedString()])
        let secret = try mine.sharedSecretFromKeyAgreement(with: other).withUnsafeBytes { Data($0) }
        let root = mac(sha([Data("transplant pairing 1".utf8), Data(id.utf8), Data(name.utf8), key, nonce, Data(its.utf8), Data(called.utf8), theirs, n]), secret)
        guard await ask(number(root)) else { throw CancellationError() }
        try await wire.send(["ok": mac(root, "mac").base64EncodedString()])
        agreed()
        guard let ok = (try await wire.message()["ok"] as? String).flatMap({ Data(base64Encoded: $0) }),
              HMAC<SHA256>.isValidAuthenticationCode(ok, authenticating: Data("device".utf8), using: SymmetricKey(data: root)) else { throw NearbyError.said("The device did not agree. Pair again") }
        return Device(id: its, name: String(called.prefix(80)), model: m["model"] as? String ?? "", key: mac(root, "key"))
    }
}

enum Delivery {
    static func digest(_ file: URL, stop: () -> Bool) throws -> String {
        let f = try FileHandle(forReadingFrom: file)
        defer { try? f.close() }
        var h = SHA256()
        while try autoreleasepool(invoking: { guard let d = try f.read(upToCount: 4 << 20), !d.isEmpty, !stop() else { return false }; h.update(data: d); return true }) {}
        return h.finalize().map { String(format: "%02x", $0) }.joined()
    }
    /// Sends one file from where the device has it. news: bytes the device has, or nil once it is checking the whole file.
    static func send(_ p: Parcel, digest: String, title: String = "", part: Int = 1, of: Int = 1, over wire: Wire, news: (Int64?) -> Void) async throws {
        let f = try FileHandle(forReadingFrom: p.file)
        defer { try? f.close() }
        let size = Int64(try f.seekToEnd())
        try await wire.send(["op": "put", "kind": p.kind.rawValue, "name": p.file.lastPathComponent, "size": size, "sha256": digest, "game": p.game, "abi": p.version, "title": title, "part": part, "of": of])
        let m = try await wire.message()
        if m["same"] as? Bool == true { news(size); return }
        guard var at = (m["have"] as? NSNumber)?.int64Value, at >= 0, at <= size else { throw NearbyError.lost }
        try f.seek(toOffset: UInt64(at))
        news(at)
        while at < size {
            guard let d = try f.read(upToCount: Int(min(1 << 20, size - at))), !d.isEmpty else { throw NearbyError.said("\(p.file.lastPathComponent) changed while it was sent. Send it again") }
            try await wire.send(d)
            at += Int64(d.count)
            news(at)
        }
        news(nil)
        guard try await wire.message()["ok"] as? Bool == true else { throw NearbyError.lost }
    }
}

@MainActor @Observable final class Nearby {
    static let shared = Nearby()

    struct Found: Identifiable, Hashable { var id: String, name: String, endpoint: NWEndpoint }
    struct Pairing { var name: String, number: String? = nil, agreed = false }
    struct Job {
        enum Phase: Equatable { case connecting, reading, sending, checking, done, failed(String) }
        var device: Device, title: String, name = "", phase = Phase.connecting
        var done: Int64 = 0, total: Int64 = 1, rate = 0.0      // bytes a second
        var app = false                                        // Transplant itself, which is only saved there
        var over: Bool { if case .failed = phase { true } else { phase == .done } }
    }
    private(set) var devices = Device.kept()
    private(set) var new = [Found]()                    // that wait to be paired
    private(set) var here = [String: NWEndpoint]()      // paired ones with their library open
    private(set) var pairing: Pairing?
    private(set) var job: Job?
    var problem = ""

    let mac: (id: String, name: String) = {
        let known = UserDefaults.standard.string(forKey: "NearbyID"), id = known ?? UUID().uuidString
        if known == nil { UserDefaults.standard.set(id, forKey: "NearbyID") }
        return (id, String((Host.current().localizedName ?? "Mac").prefix(80)))
    }()
    @ObservationIgnored private var browsers = [NWBrowser]()
    @ObservationIgnored private var lookers = 0
    @ObservationIgnored private var near = 0                    // those that also want devices without a network in common
    @ObservationIgnored private var answer: CheckedContinuation<Bool, Never>?
    @ObservationIgnored private var wire: Wire?
    @ObservationIgnored private var stopped = false

    /// Looks for devices while something needs to know. Every call with true needs one with false. idly: for the sidebar, which
    /// always looks, so only on the network. Peer-to-peer Wi-Fi takes turns with the Mac's own connection and slows it.
    func look(_ on: Bool, idly: Bool = false) {
        let was = (lookers > 0, near > 0)
        lookers += on ? 1 : -1
        if !idly { near += on ? 1 : -1 }
        guard was != (lookers > 0, near > 0) else { return }
        browsers.forEach { $0.cancel() }; browsers = []
        if lookers == 0 { new = []; here = [:]; return }
        browsers = [browse("_transplant-pair._tcp", near > 0) { $0.new = $1 }, browse("_transplant._tcp", near > 0) { n, f in n.here = Dictionary(f.map { ($0.id, $0.endpoint) }) { a, _ in a } }]
    }
    private func browse(_ type: String, _ peers: Bool, _ found: @escaping @MainActor (Nearby, [Found]) -> Void) -> NWBrowser {
        let p = NWParameters()
        p.includePeerToPeer = peers
        let b = NWBrowser(for: .bonjourWithTXTRecord(type: type, domain: nil), using: p)
        b.browseResultsChangedHandler = { [weak self, weak b] results, _ in
            let all = results.compactMap { r -> Found? in
                guard case .service(let name, _, _, _) = r.endpoint, case .bonjour(let t) = r.metadata, let id = t["id"] else { return nil }
                return Found(id: id, name: name, endpoint: r.endpoint)
            }.sorted { $0.name < $1.name }
            MainActor.assumeIsolated { if let self, let b, self.browsers.contains(where: { $0 === b }) { found(self, all) } }
        }
        b.stateUpdateHandler = { [weak self] state in
            MainActor.assumeIsolated {
                switch state {
                case .waiting, .failed: self?.problem = "This Mac cannot look for devices. Turn Wi-Fi on, and allow Transplant in System Settings > Privacy & Security > Local Network"
                case .ready: self?.problem = ""
                default: break
                }
            }
        }
        b.start(queue: .main)
        return b
    }

    /// Made-up devices, for pictures.
    func showLog(_ d: Device, _ lines: [String]) { log(of: d).show(lines) }
    func show(_ devices: [Device], new: [Found], here: [String: NWEndpoint], job: Job? = nil, pairing: Pairing? = nil) {
        self.devices = devices; self.new = new; self.here = here; self.job = job; self.pairing = pairing
    }

    // MARK: pairing

    func pair(_ f: Found) async {
        guard pairing == nil else { return }
        problem = ""
        pairing = Pairing(name: f.name)
        let w = Wire(f.endpoint, Wire.parameters())
        wire = w
        defer { w.close(); pairing = nil; wire = nil }
        do {
            try await w.open()
            let device = try await Pair.with(w, id: mac.id, name: mac.name) { number in
                await withCheckedContinuation { self.answer = $0; self.pairing?.number = number }
            } agreed: { self.pairing?.agreed = true }
            try Device.keep(devices.filter { $0.id != device.id } + [device])
            devices = Device.kept()
        } catch is CancellationError { } catch NearbyError.lost { problem = "Pairing with \(f.name) stopped. Keep Get from Your Mac open on the device, and try again" } catch { problem = error.localizedDescription }
    }
    func same(_ yes: Bool) { answer?.resume(returning: yes); answer = nil; if !yes { wire?.close() } }
    func cancelPairing() { if answer != nil { same(false) } else { wire?.close() } }
    func forget(_ d: Device) {
        if job?.device == d { cancel(); job = nil }
        builds[d.id] = nil
        logs[d.id]?.follow(false); logs[d.id] = nil
        do { try Device.keep(devices.filter { $0.id != d.id }); devices = Device.kept() } catch { problem = error.localizedDescription }
    }

    // MARK: what a device says about itself

    /// The number of the Transplant IPA that each device had when it last said so.
    private(set) var builds = UserDefaults.standard.dictionary(forKey: "NearbyBuilds") as? [String: Int] ?? [:]
    func heard(_ hello: [String: Any], from d: Device) {
        guard let n = (hello["build"] as? String).flatMap({ Int($0) }), builds[d.id] != n else { return }
        builds[d.id] = n
        UserDefaults.standard.set(builds, forKey: "NearbyBuilds")
    }
    @ObservationIgnored private var logs = [String: DeviceLog]()
    func log(of d: Device) -> DeviceLog {
        if let l = logs[d.id] { return l }
        let l = DeviceLog(d, self)
        logs[d.id] = l
        return l
    }

    // MARK: sending

    var sending: Bool { job.map { !$0.over } ?? false }
    func clear() { if !sending { job = nil } }
    func cancel() { guard sending else { return }; stopped = true; wire?.close() }

    /// Sends the files one after another. A lost connection is tried again from where it stopped.
    func send(_ parcels: [Parcel], title: String, to device: Device, at fixed: NWEndpoint? = nil) async {
        guard !sending else { return }
        look(true)
        stopped = false
        job = Job(device: device, title: title, app: parcels.first?.kind == .app)
        let awake = ProcessInfo.processInfo.beginActivity(options: [.userInitiated, .idleSystemSleepDisabled], reason: "Sending a game")
        defer { ProcessInfo.processInfo.endActivity(awake); wire = nil; look(false) }
        do {
            var sums = [String]()
            job?.phase = .reading
            for p in parcels {
                job?.name = p.file.lastPathComponent
                sums.append(try await Task.detached { [weak self] in try Delivery.digest(p.file) { DispatchQueue.main.sync { MainActor.assumeIsolated { self?.stopped ?? true } } } }.value)
                if stopped { throw CancellationError() }
            }
            var next = 0, tries = 0, furthest: Int64 = -1
            while next < parcels.count {
                do {
                    job?.phase = .connecting
                    for _ in 0..<40 where fixed == nil && here[device.id] == nil && !stopped { try await Task.sleep(for: .milliseconds(250)) }
                    if stopped { throw CancellationError() }
                    guard let endpoint = fixed ?? here[device.id] else { throw NearbyError.said("\(device.name) is not nearby. Open Transplant on it and send again") }
                    let w = Wire(endpoint, Wire.parameters(device, mac: mac.id))
                    wire = w
                    defer { w.close() }
                    try await w.open()
                    try await w.send(["v": 1, "id": mac.id, "name": mac.name, "again": tries > 0])
                    let its = try await w.message()
                    heard(its, from: device)
                    if parcels[next].kind == .app, !(its["takes"] as? [String] ?? []).contains("app") {
                        throw NearbyError.said("The Transplant on \(device.name) is too old to take its own update. Install this one another way, and the next can come like this")
                    }
                    while next < parcels.count {
                        let p = parcels[next]
                        job?.name = p.file.lastPathComponent
                        job?.total = Int64(try p.file.resourceValues(forKeys: [.fileSizeKey]).fileSize ?? 1)
                        var first: (at: ContinuousClock.Instant, bytes: Int64)?
                        try await Delivery.send(p, digest: sums[next], title: title, part: next + 1, of: parcels.count, over: w) { at in
                            guard let at else { job?.phase = .checking; return }
                            job?.phase = .sending; job?.done = at
                            if at > furthest { furthest = at; tries = 0 }
                            if let first {
                                let s = Double((ContinuousClock.now - first.at).components.seconds) + Double((ContinuousClock.now - first.at).components.attoseconds) / 1e18
                                if s > 0.5 { job?.rate = Double(at - first.bytes) / s }
                            } else { first = (.now, at) }
                        }
                        next += 1; furthest = -1
                    }
                } catch NearbyError.lost where !stopped && tries < 4 { tries += 1; try await Task.sleep(for: .seconds(2)) }
            }
            job?.phase = .done
        } catch {
            if stopped || error is CancellationError { job = nil } else { job?.phase = .failed(error.localizedDescription) }
        }
    }
}

/// The log of a device, line by line as it is written there, and kept in a file on this Mac. Nothing is lost when the connection
/// is: the device goes on from what is here, and sends the end of a run that crashed once Transplant is open there again.
@MainActor @Observable final class DeviceLog {
    enum State: Equatable { case off, away, connecting, live, notAllowed, tooOld, failed(String) }
    private(set) var state = State.off
    private(set) var lines = [String]()                 // the last ones; the file has all
    private(set) var total = 0                          // all that ever came, to know what is new
    private(set) var file: URL?
    let device: Device
    private unowned let nearby: Nearby
    @ObservationIgnored private var task: Task<Void, Never>?
    @ObservationIgnored private var run = ""
    @ObservationIgnored private var at: Int64 = 0
    @ObservationIgnored private var rest = Data()
    static let most = 5000

    init(_ d: Device, _ n: Nearby) { device = d; nearby = n }

    static let folder: URL = ProcessInfo.processInfo.environment["TRANSPLANT_LOGS"].map { URL(fileURLWithPath: $0) }
        ?? URL.libraryDirectory.appending(path: "Logs/Transplant")

    var on: Bool { task != nil }
    func follow(_ yes: Bool, at fixed: NWEndpoint? = nil) {
        if !yes { task?.cancel(); task = nil; state = .off; return }
        guard task == nil else { return }
        task = Task { [weak self] in
            self?.nearby.look(true)
            while !Task.isCancelled {
                guard let self else { return }
                if let to = fixed ?? self.nearby.here[self.device.id] { await self.listen(to) } else { self.state = .away }
                try? await Task.sleep(for: .seconds(self.state == .away ? 1 : 2))
            }
            self?.nearby.look(false)
        }
    }
    func clear() { lines = [] }
    func show(_ made: [String]) { lines = made; total = made.count; state = .live }

    private func listen(_ to: NWEndpoint) async {
        if state == .off || state == .away { state = .connecting }
        let w = Wire(to, Wire.parameters(device, mac: nearby.mac.id))
        await withTaskCancellationHandler {
            defer { w.close() }
            do {
                try await w.open()
                try await w.send(["v": 1, "id": nearby.mac.id, "name": nearby.mac.name, "for": "watch", "run": run, "from": at])
                let hello = try await w.message()
                nearby.heard(hello, from: device)
                guard let may = hello["log"] as? Bool else { state = .tooOld; return }
                guard may else { state = .notAllowed; return }
                state = .live
                while !Task.isCancelled {
                    let m = try await w.message()
                    guard let r = m["run"] as? String, let n = (m["at"] as? NSNumber)?.int64Value, let d = (m["bytes"] as? String).flatMap({ Data(base64Encoded: $0) }) else { throw NearbyError.lost }
                    take(d, run: r, at: n)
                }
            } catch NearbyError.strange { state = .failed(NearbyError.strange.localizedDescription) } catch { if !Task.isCancelled { state = .away } }
        } onCancel: { w.close() }
    }
    private func take(_ d: Data, run r: String, at n: Int64) {
        if r != run {
            if !rest.isEmpty { add([String(decoding: rest, as: UTF8.self)]); rest = Data() }
            if !run.isEmpty { add(["", "Transplant was opened again", ""]) }
            run = r
            begin()
        } else if n != at { add(["", "Some lines are missing here", ""]); rest = Data() }
        at = n + Int64(d.count)
        if let file, let f = try? FileHandle(forWritingTo: file) { _ = try? f.seekToEnd(); try? f.write(contentsOf: d); try? f.close() }
        rest += d
        guard let end = rest.lastIndex(of: 10) else { return }
        add(String(decoding: rest[rest.startIndex..<end], as: UTF8.self).components(separatedBy: "\n"))
        rest = Data(rest[rest.index(after: end)...])
    }
    private func add(_ new: [String]) {
        lines += new; total += new.count
        if lines.count > Self.most { lines.removeFirst(lines.count - Self.most) }
    }
    /// A file for each run. The last 30 stay.
    private func begin() {
        let m = FileManager.default, f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX"); f.dateFormat = "yyyy-MM-dd HH.mm.ss"
        try? m.createDirectory(at: Self.folder, withIntermediateDirectories: true)
        let name = device.name.replacing("/", with: "-").replacing(":", with: "-")
        let u = Self.folder.appending(path: "\(f.string(from: .now)) \(name) \(run.prefix(4)).log")
        file = m.createFile(atPath: u.path, contents: nil, attributes: [.posixPermissions: 0o600]) ? u : nil
        let old = ((try? m.contentsOfDirectory(at: Self.folder, includingPropertiesForKeys: nil)) ?? []).filter { $0.pathExtension == "log" }.sorted { $0.lastPathComponent > $1.lastPathComponent }
        old.dropFirst(30).forEach { try? m.removeItem(at: $0) }
    }
}

// Sends games to Transplant on an iPhone or iPad over the air. ios/Nearby.h says how the two find, pair with and talk to each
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
struct Parcel { enum Kind: String { case game, files }; var kind: Kind, file: URL, game: String, version: String }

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
    static func send(_ p: Parcel, digest: String, over wire: Wire, news: (Int64?) -> Void) async throws {
        let f = try FileHandle(forReadingFrom: p.file)
        defer { try? f.close() }
        let size = Int64(try f.seekToEnd())
        try await wire.send(["op": "put", "kind": p.kind.rawValue, "name": p.file.lastPathComponent, "size": size, "sha256": digest, "game": p.game, "abi": p.version])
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
    @ObservationIgnored private var answer: CheckedContinuation<Bool, Never>?
    @ObservationIgnored private var wire: Wire?
    @ObservationIgnored private var stopped = false

    /// Looks for devices while something needs to know. Every call with true needs one with false.
    func look(_ on: Bool) {
        lookers += on ? 1 : -1
        if on, lookers == 1 { browsers = [browse("_transplant-pair._tcp") { $0.new = $1 }, browse("_transplant._tcp") { n, f in n.here = Dictionary(f.map { ($0.id, $0.endpoint) }) { a, _ in a } }] }
        if lookers == 0 { browsers.forEach { $0.cancel() }; browsers = []; new = []; here = [:] }
    }
    private func browse(_ type: String, _ found: @escaping @MainActor (Nearby, [Found]) -> Void) -> NWBrowser {
        let p = NWParameters()
        p.includePeerToPeer = true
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
        do { try Device.keep(devices.filter { $0.id != d.id }); devices = Device.kept() } catch { problem = error.localizedDescription }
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
        job = Job(device: device, title: title)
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
                    try await w.send(["v": 1, "id": mac.id, "name": mac.name])
                    _ = try await w.message()
                    while next < parcels.count {
                        let p = parcels[next]
                        job?.name = p.file.lastPathComponent
                        job?.total = Int64(try p.file.resourceValues(forKeys: [.fileSizeKey]).fileSize ?? 1)
                        var first: (at: ContinuousClock.Instant, bytes: Int64)?
                        try await Delivery.send(p, digest: sums[next], over: w) { at in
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

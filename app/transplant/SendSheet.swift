// Getting a game to an iPhone or iPad: over the air to a paired device, or as files.
import SwiftUI
import UniformTypeIdentifiers

struct SendSheet: View {
    var port: Port
    var nearby = Nearby.shared
    @Environment(\.dismiss) private var dismiss
    @State private var forgetting: Device?
    @State private var chosen: URL?          // a zip for a build that made none

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 14) {
                CoverView(port: port, radius: 5).frame(width: 40, height: 60)
                VStack(alignment: .leading, spacing: 2) {
                    Text("Send to iPhone or iPad").font(.title2.bold())
                    Text(port.settings.title).foregroundStyle(.secondary)
                }
            }
            .padding([.horizontal, .top], 20)
            Form {
                game
                if !port.parcels.isEmpty || port.finished("iphone") == nil { devices }
                Section { PhoneAppRow() } header: { Text("The Transplant app") } footer: {
                    Text("The device needs it once, and again after an update here. Sign and install it with the tool you use.").font(.callout).foregroundStyle(.secondary).frame(maxWidth: .infinity, alignment: .leading)
                }
                separate
            }
            .formStyle(.grouped).scrollBounceBehavior(.basedOnSize)
            HStack {
                if nearby.sending { Text("Sending goes on when you close this").font(.callout).foregroundStyle(.secondary) }
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction)
            }
            .padding(20)
        }
        .frame(width: 560, height: 600)
        .overlay { if let p = nearby.pairing { PairingCard(pairing: p, nearby: nearby) } }
        .onAppear { if !Demo.on { nearby.look(true) } }
        .onDisappear { if !Demo.on { nearby.cancelPairing(); nearby.look(false); nearby.clear() } }
        .confirmationDialog("Forget \(forgetting?.name ?? "")?", isPresented: Binding { forgetting != nil } set: { if !$0 { forgetting = nil } }, presenting: forgetting) { d in
            Button("Forget Device", role: .destructive) { nearby.forget(d) }
        } message: { _ in Text("This Mac can no longer send games to it until you pair them again. The games on it stay.") }
    }

    private var parcels: [Parcel] {
        let made = port.parcels
        guard let zip = chosen, let first = made.first, made.count == 1 else { return made }
        return made + [Parcel(kind: .files, file: zip, game: first.game, version: first.version)]
    }

    // MARK: the files

    @ViewBuilder private var game: some View {
        Section("Game") {
            if let f = port.finished("library"), !port.parcels.isEmpty {
                row("shippingbox.fill", (f.file as NSString).lastPathComponent, size(f.packageBytes ?? 0) + (f.gameFiles == "inside" ? ", with the game’s files" : ", without the game’s files")) { file(URL(fileURLWithPath: f.file)) }
                if f.zipBytes > 0, port.parcels.count > 1 {
                    row("doc.zipper", (f.zip as NSString).lastPathComponent, "Game files, \(size(f.zipBytes)). Sent once, and again only when they change") { file(URL(fileURLWithPath: f.zip)) }
                } else if f.gameFiles != "inside" {
                    row("doc.zipper", chosen?.lastPathComponent ?? "Game files", chosen == nil ? "This build made no zip. The game needs one to play" : "Sent with the game") { Button("Choose…") { chooseZip() } }
                }
            } else {
                row("shippingbox", "Transplant game", "One .transplant file for the library on your iPhone or iPad") {
                    Button(port.building ? "Building…" : "Build") { port.target = "library"; Task { await port.build() }; dismiss() }.disabled(!port.canBuild)
                }
            }
        }
    }
    private func file(_ url: URL) -> some View {
        HStack(spacing: 6) {
            ShareLink(item: url) { Image(systemName: "square.and.arrow.up") }.help("Send with AirDrop or another app").accessibilityLabel("Share")
            Button("Show") { NSWorkspace.shared.activateFileViewerSelecting([url]) }.help("Show in Finder")
        }
    }
    private func size(_ n: Int64) -> String { n.formatted(.byteCount(style: .file)) }
    private func chooseZip() {
        let p = NSOpenPanel()
        p.allowedContentTypes = [.zip]
        p.message = "Choose a zip of \(port.settings.title)’s files"; p.prompt = "Use"
        if p.runModal() == .OK { chosen = p.url }
    }

    // MARK: devices

    @ViewBuilder private var devices: some View {
        Section {
            ForEach(nearby.devices) { d in
                row(d.symbol, d.name, words(d)) {
                    if let job = nearby.job, job.device == d, !job.over { Button("Cancel") { if Demo.on { Demo.nearby() } else { nearby.cancel() } } }
                    else { Button("Send") { if Demo.on { Demo.nearby(sending: true); return }; Task { await nearby.send(parcels, title: port.settings.title, to: d) } }.disabled(nearby.sending || nearby.here[d.id] == nil || parcels.isEmpty) }
                    Menu { Button("Forget Device…") { forgetting = d } } label: { Image(systemName: "ellipsis") }.menuStyle(.button).buttonStyle(.borderless).menuIndicator(.hidden).fixedSize().accessibilityLabel("More for \(d.name)")
                }
                if let job = nearby.job, job.device == d { SendingBar(job: job) }
            }
            ForEach(nearby.new.filter { f in !nearby.devices.contains { $0.id == f.id } }) { f in
                row(Device.symbol(f.name), f.name, "Ready to pair") { Button("Pair…") { if Demo.on { Demo.nearby(pairing: true); return }; Task { await nearby.pair(f) } }.disabled(nearby.pairing != nil || nearby.sending) }
            }
            if !nearby.problem.isEmpty { Label(nearby.problem, systemImage: "exclamationmark.triangle.fill").foregroundStyle(.secondary).symbolRenderingMode(.multicolor) }
        } header: {
            HStack { Text("Nearby"); if !Demo.on { ProgressView().controlSize(.mini).accessibilityLabel("Looking for devices") } }
        } footer: {
            Text(nearby.devices.isEmpty ? "To pair, open Transplant on your iPhone or iPad, tap +, then Get from Your Mac. No cable or shared network is needed, only Wi-Fi turned on."
                 : "Open Transplant on the device to send. To add another, open + and Get from Your Mac there.")
                .font(.callout).foregroundStyle(.secondary).frame(maxWidth: .infinity, alignment: .leading)
        }
    }
    private func words(_ d: Device) -> String { nearby.here[d.id] == nil ? "Not nearby. Open Transplant on it" : "Nearby" }

    // MARK: an app of its own

    private var separate: some View {
        Section {
            let f = port.finished("iphone")
            row("app.badge", f.map { ($0.ipa as NSString).lastPathComponent } ?? "Separate app", f == nil ? "An IPA with only this game. You sign and install it" : "Sign and install it with the tool you use") {
                if let f { file(URL(fileURLWithPath: f.ipa)) }
                else { Button("Build") { port.target = "iphone"; Task { await port.build() }; dismiss() }.disabled(port.building || port.looking || !port.scan.stop.isEmpty) }
            }
            if let f, !f.zip.isEmpty, f.zip != port.finished("library")?.zip || port.parcels.isEmpty {
                row("doc.zipper", (f.zip as NSString).lastPathComponent, "Game files, \(size(f.zipBytes)). The app asks for them when it first opens") { file(URL(fileURLWithPath: f.zip)) }
            }
        } header: { Text("Without the Transplant app") }
    }

    private func row(_ symbol: String, _ title: String, _ detail: String, @ViewBuilder _ action: () -> some View) -> some View {
        HStack(spacing: 12) {
            Image(systemName: symbol).font(.title3).foregroundStyle(.secondary).frame(width: 26)
            VStack(alignment: .leading, spacing: 2) {
                Text(title).lineLimit(1).truncationMode(.middle)
                Text(detail).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            Spacer(minLength: 8)
            action()
        }
    }
}

struct SendingBar: View {
    var job: Nearby.Job
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            switch job.phase {
            case .sending: ProgressView(value: Double(job.done), total: Double(max(job.total, job.done, 1)))
            case .done, .failed: EmptyView()
            default: ProgressView().progressViewStyle(.linear)
            }
            HStack(alignment: .firstTextBaseline, spacing: 6) {
                if job.phase == .done { Image(systemName: "checkmark.circle.fill").foregroundStyle(.green) }
                if case .failed = job.phase { Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange) }
                Text(words).font(.callout).foregroundStyle(.secondary).monospacedDigit().fixedSize(horizontal: false, vertical: true)
            }
        }
        .accessibilityElement(children: .combine)
    }
    private var words: String {
        func size(_ n: Int64) -> String { n.formatted(.byteCount(style: .file)) }
        switch job.phase {
        case .reading: return "Reading \(job.name)"
        case .connecting: return "Connecting"
        case .sending:
            var s = "\(job.name): \(size(job.done)) of \(size(job.total))"
            if job.rate > 0, job.total - job.done > Int64(job.rate * 3) {
                s += ", about " + Duration.seconds(Double(job.total - job.done) / job.rate).formatted(.units(allowed: [.hours, .minutes, .seconds], width: .wide, maximumUnitCount: 1)) + " left"
            }
            return s
        case .checking: return "\(job.device.name) is checking and \(job.app ? "saving" : "adding") \(job.name)"
        case .done: return job.app ? "\(job.title) is on \(job.device.name). Press Install there" : "\(job.title) is in the library on \(job.device.name)"
        case .failed(let why): return why
        }
    }
}

/// The transfer on the game's page, once the sheet is closed.
struct SendingNotice: View {
    var port: Port, library: Library
    var nearby = Nearby.shared
    var body: some View {
        if let job = nearby.job, job.title == port.settings.title, library.sheet == nil {
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 6) {
                    Text(job.phase == .done ? "Sent to \(job.device.name)" : "Sending to \(job.device.name)").fontWeight(.semibold)
                    SendingBar(job: job)
                }
                if job.over { Button("OK") { nearby.clear() } } else { Button("Cancel") { nearby.cancel() } }
            }
            .padding(12).background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 10, style: .continuous))
        }
    }
}

/// Over the sheet while a device is paired: the number, and whether it is the same there.
struct PairingCard: View {
    var pairing: Nearby.Pairing, nearby: Nearby
    var body: some View {
        ZStack {
            Color.black.opacity(0.25)
            VStack(spacing: 14) {
                if let n = pairing.number, !pairing.agreed {
                    Text("Does \(pairing.name) show this number?").font(.headline)
                    Text(n.prefix(3) + " " + n.suffix(3)).font(.system(size: 44, weight: .bold, design: .rounded)).monospacedDigit().textSelection(.enabled)
                        .accessibilityLabel(n.map(String.init).joined(separator: " "))
                    Text("If the numbers differ, something else is answering. Cancel and try again.").font(.callout).foregroundStyle(.secondary).multilineTextAlignment(.center)
                    HStack {
                        Button("Cancel", role: .cancel) { if Demo.on { Demo.nearby() } else { nearby.same(false) } }.keyboardShortcut(.cancelAction)
                        Button("It Matches") { if Demo.on { Demo.nearby() } else { nearby.same(true) } }.buttonStyle(.borderedProminent).keyboardShortcut(.defaultAction)
                    }
                    .controlSize(.large)
                } else {
                    ProgressView()
                    Text(pairing.agreed ? "Choose It Matches on \(pairing.name)" : "Connecting to \(pairing.name)").font(.headline)
                    Button("Cancel", role: .cancel) { nearby.cancelPairing() }.keyboardShortcut(.cancelAction)
                }
            }
            .padding(28).frame(width: 380)
            .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 16, style: .continuous)).shadow(radius: 20)
        }
        .accessibilityAddTraits(.isModal)
    }
}

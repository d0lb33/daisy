// Transplant for the Mac: add a game folder, check what was found, choose how Steam is answered, and build.
import SwiftUI

final class Delegate: NSObject, NSApplicationDelegate {
    @MainActor static let library = Library()
    func application(_ app: NSApplication, open urls: [URL]) {
        for url in urls where url.isFileURL { Task { @MainActor in await Delegate.library.add(url) } }
    }
#if SNAPSHOT
    func applicationDidFinishLaunching(_ n: Notification) { Task { @MainActor in await Snapshot.run(Delegate.library) } }
#endif
    func applicationShouldTerminateAfterLastWindowClosed(_ app: NSApplication) -> Bool { true }
    func applicationShouldTerminate(_ app: NSApplication) -> NSApplication.TerminateReply {
        let busy = Delegate.library.ports.filter { $0.building && $0.outside == nil }      // one from outside goes on without the app
        guard let port = busy.first else { return .terminateNow }
        let ask = NSAlert()
        ask.messageText = "Stop building \(port.settings.title)?"
        ask.informativeText = "Finished parts are kept, so the next build continues from there."
        ask.addButton(withTitle: "Keep building"); ask.addButton(withTitle: "Stop and quit")
        guard ask.runModal() == .alertSecondButtonReturn else { return .terminateCancel }
        busy.forEach { $0.stop() }
        return .terminateNow
    }
}

@main struct TransplantApp: App {
    @NSApplicationDelegateAdaptor(Delegate.self) var delegate
    var body: some Scene {
        Window("Transplant", id: "main") { Main(library: Delegate.library).frame(minWidth: 760, minHeight: 520) }
            .defaultSize(width: 920, height: 780)
            .commands {
                CommandGroup(replacing: .newItem) {
                    Button("Add Game…") { Delegate.library.choose() }.keyboardShortcut("o")
                }
            }
    }
}

struct Main: View {
    @Bindable var library: Library
    @State private var over = false
    @State private var removing: Port?

    var body: some View {
        NavigationSplitView {
            List(library.ports, selection: $library.selected) { port in
                VStack(alignment: .leading, spacing: 2) {
                    Text(port.settings.title)
                    if port.building { ProgressView(value: port.fraction).controlSize(.small) }
                }
                .tag(port)
                .contextMenu {
                    Button("Export Settings and Logs…") { Task { await port.export() } }.disabled(port.exporting)
                    Button("Remove…") { removing = port }.disabled(port.building)
                }
            }
            .onDeleteCommand { if let port = library.selected, !port.building { removing = port } }
            .navigationSplitViewColumnWidth(min: 170, ideal: 200)
            .safeAreaInset(edge: .bottom) {
                HStack {
                    Button { library.choose() } label: { Label("Add game", systemImage: "plus").frame(maxWidth: .infinity) }
                        .disabled(library.adding != nil)
                    Button { removing = library.selected } label: { Label("Remove game", systemImage: "minus").labelStyle(.iconOnly).frame(height: 16) }
                        .disabled(library.selected?.building ?? true).help("Remove the selected game from the list")
                }
                .controlSize(.large).padding(12)
            }
        } detail: {
            if let name = library.adding {
                VStack(spacing: 12) { ProgressView(); Text("Looking through \(name)").foregroundStyle(.secondary) }
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else if let port = library.selected {
                PortView(port: port).id(ObjectIdentifier(port))
            } else {
                ContentUnavailableView {
                    Label("Add a game", systemImage: "square.and.arrow.down")
                } description: {
                    Text("Drop the folder of an installed Windows game here. Transplant reads it and leaves it as it is.")
                } actions: {
                    Button("Choose folder") { library.choose() }.buttonStyle(.borderedProminent)
                }
            }
        }
        .dropDestination(for: URL.self) { urls, _ in
            guard let url = urls.first(where: \.isFileURL) else { return false }
            Task { await library.add(url) }
            return true
        } isTargeted: { over = $0 }
        .overlay { if over { RoundedRectangle(cornerRadius: 10).strokeBorder(.tint, lineWidth: 3).padding(4).allowsHitTesting(false) } }
        .confirmationDialog("Remove \(removing?.settings.title ?? "")?", isPresented: Binding { removing != nil } set: { if !$0 { removing = nil } }, presenting: removing) { port in
            Button("Remove from list") { Task { await library.remove(port, trash: false) } }
            if port.hasBuild {
                Button("Remove and move builds to Trash", role: .destructive) { Task { await library.remove(port, trash: true) } }
            }
            Button("Cancel", role: .cancel) {}
        } message: { port in
            Text("The game's folder, zips and IPAs stay where they are.\(port.hasBuild ? " Its settings and builds, with any Mac app made here, stay too unless you move them to the Trash." : "")")
        }
        .alert("Something went wrong", isPresented: Binding { library.problem != nil } set: { if !$0 { library.problem = nil } }) {
            Button("OK") {}
        } message: { Text(library.problem ?? "") }
    }
}

struct PortView: View {
    @Bindable var port: Port

    var body: some View {
        Form {
            Section {
                TextField("Name", text: $port.settings.title)
                if !port.starters.isEmpty || port.settings.launcher != nil {
                    Picker("Starts with", selection: Binding { port.settings.launcher ?? "" } set: { exe in Task { await port.start(with: exe) } }) {
                        Text("The game's own program").tag("")
                        Divider()
                        ForEach(port.starters, id: \.exe) { Text($0.exe).tag($0.exe) }
                    }
                }
                Picker(port.settings.launcher == nil ? "Program" : "Then runs",
                       selection: Binding { port.settings.exe } set: { exe in Task { await port.look(program: exe) } }) {
                    ForEach(port.scan.programs.filter { $0.exe != port.settings.launcher }, id: \.exe) { Text($0.exe).tag($0.exe) }
                }
                if port.settings.launcher != nil {
                    Toggle(isOn: Binding { port.settings.skipLauncher == true } set: { skip in Task { await port.look(skip: skip) } }) {
                        Text("Skip the launcher")
                        Text(port.launcher.isEmpty ? "The game starts directly, with the launch options below."
                             : "The launcher runs first, and the game starts when it closes. Turn this on if the launcher does not draw its window or does not start the game.")
                    }
                } else if let offer = port.offer {
                    HStack {
                        Label("\(offer.launcher) looks like a launcher for \(offer.game)", systemImage: "arrow.turn.down.right").foregroundStyle(.secondary)
                        Spacer()
                        Button("Start with it") { Task { await port.start(with: offer.launcher) } }
                    }
                }
                LabeledContent("Folder") {
                    HStack {
                        Text((port.settings.folder as NSString).abbreviatingWithTildeInPath).lineLimit(1).truncationMode(.middle)
                        Button("Show") { NSWorkspace.shared.selectFile(nil, inFileViewerRootedAtPath: port.settings.folder) }
                    }
                }
                LabeledContent("Kind", value: kind)
                if !port.scan.preset.isEmpty {
                    Label("Started from the settings tested in games/\(port.scan.preset).args", systemImage: "checkmark.seal").foregroundStyle(.secondary)
                }
                if !port.scan.stop.isEmpty { Label(port.scan.stop, systemImage: "xmark.octagon").foregroundStyle(.red) }
                ForEach(port.scan.notes, id: \.self) { Label($0, systemImage: "info.circle").foregroundStyle(.secondary) }
            }
            if port.scan.bits == 32 {
                Section {
                    if let files = port.launcherGroup { GroupRow(port: port, group: files, launcher: true) }
                    ForEach(port.scan.groups) { GroupRow(port: port, group: $0) }
                } header: {
                    Text("Files to translate")
                } footer: {
                    HStack {
                        Text("\(port.total) \(port.total == 1 ? "file" : "files"), with the program\(port.launcher.isEmpty ? "" : "s")").foregroundStyle(.secondary)
                        Spacer()
                        if port.looking { ProgressView().controlSize(.small) }
                        Button("Look again") { Task { await port.look() } }
                    }
                }
            }
            if let runtime = port.scan.runtime, !port.missing.isEmpty || !port.unsure.isEmpty || !port.added.isEmpty || !runtime.absent.isEmpty { LackingSection(port: port, absent: runtime.absent) }
            SteamSection(port: port)
            Section("Options") {
                TextField(text: $port.settings.launch, prompt: Text("None")) {
                    Text("Launch options")
                    if !port.launcher.isEmpty { Text("The game gets these after the ones its launcher gives it") }
                }
                if port.scan.bits == 32 {
                    Picker("Touch controls act as", selection: $port.settings.touch) {
                        Text("Xbox controller").tag("xinput")
                        Text("DirectInput gamepad").tag("dinput")
                        Text("Keyboard and mouse").tag("keyboard")
                    }
                    Toggle("Menu button sends Escape", isOn: $port.settings.menuEscape)
                }
            }
            Section("How the app gets the game") {
                let size = port.scan.bytes.formatted(.byteCount(style: .file))
                Choice(picked: $port.settings.gameFiles, id: "blocks", title: "Compressed zip (DAISYZ)", detail: "The smallest. The app can play from it without unpacking the large files. Takes the longest to make.")
                Choice(picked: $port.settings.gameFiles, id: "plain", title: "Plain zip", detail: "Up to \(size). Quicker to make, and any zip program can open it. The app can play from it too.")
                Choice(picked: $port.settings.gameFiles, id: "none", title: "No zip", detail: "For when you have one already. The app also takes the game's folder.")
                Choice(picked: $port.settings.gameFiles, id: "inside", title: "Inside the app", detail: "Nothing to add later, but the app holds all \(size), and so does every new build.")
            }
        }
        .formStyle(.grouped)
        .disabled(port.building || port.looking)
        .safeAreaInset(edge: .bottom, spacing: 0) { BuildBar(port: port) }
        .navigationTitle(port.settings.title)
        .task { if port.scan.bits == 32, port.scan.runtime == nil, !port.building { await port.look() } }   // added before this was looked for
    }

    var kind: String {
        [port.scan.engine, "\(port.scan.bits)-bit", port.scan.bytes.formatted(.byteCount(style: .file))].filter { !$0.isEmpty }.joined(separator: ", ")
    }
}

struct GroupRow: View {
    var port: Port, group: FileGroup, launcher = false
    @State private var open = false
    func isOn(_ f: GameFile) -> Bool { launcher ? port.isOnForLauncher(f) : port.isOn(f) }
    func askers(_ f: GameFile) -> [String] { launcher ? port.launcherAskers(f) : port.askers(f) }

    var body: some View {
        let on = group.files.filter(isOn).count
        DisclosureGroup(isExpanded: $open) {
            ForEach(group.files) { FileRow(port: port, file: $0, launcher: launcher) }
        } label: {
            Toggle(isOn: Binding { on > 0 } set: { launcher ? port.setForLauncher(group.files, $0) : port.set(group, $0) }) {
                HStack(alignment: .firstTextBaseline) {
                    VStack(alignment: .leading) {
                        Text(group.title)
                        Text(group.detail).font(.callout).foregroundStyle(.secondary)
                        ForEach(group.files.filter { !isOn($0) && !askers($0).isEmpty }) { f in
                            Label("\(f.name) is off, but \(askers(f).prefix(3).formatted()) needs it to start", systemImage: "exclamationmark.triangle")
                                .font(.callout).foregroundStyle(.orange)
                        }
                    }
                    Spacer()
                    Text(on == group.files.count ? "\(on)" : "\(on) of \(group.files.count)").monospacedDigit().foregroundStyle(.secondary)
                }
            }
        }
    }
}

struct FileRow: View {
    var port: Port, file: GameFile, launcher = false
    var on: Bool { launcher ? port.isOnForLauncher(file) : port.isOn(file) }
    var body: some View {
        Toggle(isOn: Binding { on } set: { launcher ? port.setForLauncher([file], $0) : port.set(file, $0) }) {
            Text(file.name).help(file.path)
            if !note.isEmpty { Text(note) }
        }
        .toggleStyle(.checkbox)
    }
    var note: String {
        if file.own { return "Transplant's own version is used first" }
        if on { return "" }
        let askers = launcher ? port.launcherAskers(file) : port.askers(file)
        return askers.isEmpty ? "" : "\(askers.prefix(3).formatted()) asks for this when it starts"
    }
}

/// What the game counts on Windows to have.
struct LackingSection: View {
    var port: Port, absent: [String]
    var body: some View {
        Section {
            ForEach(port.missing) { f in
                HStack(alignment: .firstTextBaseline) {
                    Label {
                        Text("\(f.name) is missing")
                        Text("\(f.askedBy.prefix(3).formatted()) needs it to start. "
                             + (f.product.isEmpty ? "It is not in this folder, so the game may not be complete." : "It is part of \(f.product), a free download from Microsoft."))
                            .font(.callout).foregroundStyle(.secondary)
                    } icon: { Image(systemName: "exclamationmark.triangle").foregroundStyle(.orange) }
                    Spacer()
                    if !f.product.isEmpty { Button("Add file…") { Task { await port.addMissing() } } }
                }
            }
            ForEach(port.added) { f in
                Label {
                    Text(f.name)
                    Text("\(f.product). " + (f.source == "DAISY" ? "Comes with DAISY." : "Taken from \(f.source).")).font(.callout).foregroundStyle(.secondary)
                } icon: { Image(systemName: "checkmark.circle").foregroundStyle(.green) }
            }
            ForEach(port.unsure) { f in
                Label("\(f.askedBy.prefix(3).formatted()) asks for \(f.name), which is not in this folder. The game may not need it.", systemImage: "info.circle").foregroundStyle(.secondary)
            }
            if !absent.isEmpty {
                Label("Transplant does not have these parts of Windows yet: \(absent.formatted()). Many games run without them.", systemImage: "info.circle").foregroundStyle(.secondary)
            }
        } header: {
            Text("Files the game lacks")
        } footer: {
            if !port.added.isEmpty { Text("Transplant puts the checked files in the app for you. Your game folder stays as it is.").foregroundStyle(.secondary) }
        }
    }
}

struct SteamSection: View {
    @Bindable var port: Port
    @State private var open = false
    var body: some View {
        Section("Steam") {
            choice("none", "No Steam", "Transplant answers for Steam, without an account. Some games stop at their menu this way.")
            choice("account", "My Steam account", "Steam on this Mac confirms that you own the game while it builds. The app then plays offline.")
            if port.settings.steam == "account" {
                TextField("Steam App ID", value: $port.settings.steamAppID, format: .number.grouping(.never)).padding(.leading, 26)
            }
            choice("game", "The game's own Steam files", "Uses the steam_api.dll in the game folder as it is. Valve's original expects the Steam program, which an iPhone does not have.")
            Label { Text(used) } icon: { Image(systemName: "arrow.turn.down.right") }.foregroundStyle(.secondary)
            if port.settings.steam == "game", !extra.isEmpty {
                DisclosureGroup(isExpanded: $open) {
                    ForEach(extra) { f in
                        Toggle(f.path, isOn: Binding { port.isOn(f) } set: { port.set(f, $0) }).toggleStyle(.checkbox)
                    }
                } label: {
                    VStack(alignment: .leading) {
                        Text("Steam program files: \(on == 0 ? "none" : "\(on)") of \(extra.count) on")
                        Text("Parts of the Steam program that are also in this folder. The choice above works the same with these off.")
                            .font(.callout).foregroundStyle(.secondary)
                    }
                }
            }
        }
    }

    var extra: [GameFile] { port.scan.steam.files.filter { $0.id != "steam_api.dll" } }
    var on: Int { extra.filter(port.isOn).count }
    /// Whose Steam code goes into the app, in one line.
    var used: String {
        let own = port.scan.steam.files.first { $0.id == "steam_api.dll" }?.path
        if port.settings.steam == "game", let own { return "This build uses the game's \(own). None of Transplant's Steam code goes in." }
        return (port.settings.steam == "account" ? "This build uses Transplant's Steam code." : "This build uses Transplant's stand-in for Steam.")
            + (own.map { " The game's \($0) is not used." } ?? "")
            + (port.settings.steam == "account" && !port.launcher.isEmpty ? " The launcher runs without Steam." : "")
    }

    func choice(_ id: String, _ title: String, _ detail: String) -> some View {
        Choice(picked: $port.settings.steam, id: id, title: title, detail: detail, why: port.scan.steam.choices[id] ?? "")
    }
}

/// One of a few options with an explanation. why: the reason it cannot be picked here.
struct Choice: View {
    @Binding var picked: String
    var id: String, title: String, detail: String, why = ""
    var body: some View {
        Button { picked = id } label: {
            HStack(alignment: .firstTextBaseline, spacing: 10) {
                Image(systemName: picked == id ? "largecircle.fill.circle" : "circle")
                    .foregroundStyle(picked == id ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary))
                VStack(alignment: .leading, spacing: 2) {
                    Text(title)
                    Text(why.isEmpty ? detail : why).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 0)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!why.isEmpty)
        .accessibilityAddTraits(picked == id ? .isSelected : [])
    }
}

struct BuildBar: View {
    @Bindable var port: Port
    @State private var showLog = false

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Divider()
            Group {
                status
                if showLog {
                    ScrollViewReader { view in
                        ScrollView {
                            Text(port.log.suffix(400).joined(separator: "\n")).font(.system(size: 11, design: .monospaced))
                                .textSelection(.enabled).frame(maxWidth: .infinity, alignment: .leading)
                            Color.clear.frame(height: 1).id("end")
                        }
                        .frame(height: 170)
                        .onChange(of: port.log.count) { view.scrollTo("end") }
                        .onAppear { view.scrollTo("end") }
                    }
                }
                HStack {
                    Picker("Build for", selection: $port.target) {
                        if port.scan.bits == 32 { Text("This Mac").tag("mac") }
                        Text("iPhone and iPad").tag("iphone")
                    }
                    .pickerStyle(.segmented).fixedSize().disabled(port.building)
                    Spacer()
                    Button("Settings files") { NSWorkspace.shared.selectFile(port.place.path + "/modules.args", inFileViewerRootedAtPath: port.place.path) }
                    Button("Export") { Task { await port.export() } }.disabled(port.exporting)
                        .help("Save this game's settings and logs as a zip, to send to someone who can help")
                    Button(showLog ? "Hide log" : "Show log") { showLog.toggle() }
                    if port.building {
                        Button("Stop") { port.stop() }
                    } else {
                        Button("Build") { Task { await port.build() } }
                            .buttonStyle(.borderedProminent).keyboardShortcut("b")
                            .disabled(!port.scan.stop.isEmpty || port.looking)
                    }
                }
            }
            .padding(.horizontal, 20)
        }
        .padding(.bottom, 14)
        .background(Color(nsColor: .windowBackgroundColor))
    }

    @ViewBuilder var status: some View {
        if !port.problem.isEmpty { Label(port.problem, systemImage: "exclamationmark.triangle").foregroundStyle(.red) }
        if !port.missing.isEmpty, !port.building {
            HStack {
                Label("\(port.missing.map(\.name).formatted()) \(port.missing.count == 1 ? "is" : "are") missing. The game may not start", systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
                Spacer()
                if port.missing.contains(where: { !$0.product.isEmpty }) { Button("Add file…") { Task { await port.addMissing() } } }
            }
        }
        if let e = port.ending { EndingView(port: port, ending: e) }
        switch port.phase {
        case .idle:
            if port.target == "mac", port.macApp != nil {
                HStack { Label(port.playing ? "The game is open" : "The Mac app from the last build", systemImage: "macwindow").foregroundStyle(.secondary); Spacer(); run }
            }
        case .building:
            ProgressView(value: port.fraction) { Text(port.words).lineLimit(1) } currentValueLabel: {
                if port.outside != nil { Text("Started outside this app, by a terminal or an agent") }
            }
        case .failed(let why):
            if why != port.problem { Label(why, systemImage: "exclamationmark.triangle").foregroundStyle(.red).textSelection(.enabled) }
        case .done(let f):
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Label(f.app.isEmpty ? "\((f.ipa as NSString).lastPathComponent) is ready to sign and install" : "The Mac app is ready", systemImage: "checkmark.circle")
                    if !f.steam.isEmpty { Text("Steam: \(f.steam)").font(.callout).foregroundStyle(.secondary) }
                    if f.zipBytes > 0 { Text("Game zip: \(f.zipBytes.formatted(.byteCount(style: .file))), from \(port.scan.bytes.formatted(.byteCount(style: .file))) of files").font(.callout).foregroundStyle(.secondary) }
                    if f.gameFiles == "none" { Text("When it opens, give it a zip you made before or the game's folder").font(.callout).foregroundStyle(.secondary) }
                    if !f.added.isEmpty { Text("Microsoft files in the app: \(f.added.formatted())").font(.callout).foregroundStyle(.secondary) }
                }
                Spacer()
                if !f.zip.isEmpty { Button("Show game zip") { NSWorkspace.shared.selectFile(f.zip, inFileViewerRootedAtPath: "") } }
                if f.app.isEmpty { Button("Show IPA") { NSWorkspace.shared.selectFile(f.ipa, inFileViewerRootedAtPath: "") } }
                else { run }
            }
        }
    }

    @ViewBuilder var run: some View {
        if port.closed { Text("The game closed").foregroundStyle(.secondary) }
        Button(port.closed ? "Find out why" : "Check last run") { Task { await port.findOut() } }.disabled(port.asking || port.playing)
            .help("Reads the log of the last time the game ran here. macOS may ask whether Transplant can read it")
        Button("Open") { Task { await port.open() } }.disabled(port.playing)
    }
}

struct EndingView: View {
    var port: Port, ending: Ending
    var body: some View {
        HStack(alignment: .top) {
            Image(systemName: ending.advice.isEmpty ? "checkmark.circle" : "exclamationmark.bubble")
            VStack(alignment: .leading, spacing: 4) {
                Text(ending.title).bold()
                Text(ending.detail)
                if !ending.said.isEmpty { Text("The game said: “\(ending.said)”").lineLimit(4) }
                if !ending.advice.isEmpty { Text(ending.advice + ".") }
            }
            .textSelection(.enabled).frame(maxWidth: .infinity, alignment: .leading)
            Button { port.ending = nil } label: { Image(systemName: "xmark") }.buttonStyle(.plain).help("Close").accessibilityLabel("Close")
        }
        .padding(10).background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 8))
    }
}

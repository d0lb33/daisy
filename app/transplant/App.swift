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
        let busy = Delegate.library.ports.filter(\.building)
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

    var body: some View {
        NavigationSplitView {
            List(library.ports, selection: $library.selected) { port in
                VStack(alignment: .leading, spacing: 2) {
                    Text(port.settings.title)
                    if port.building { ProgressView(value: port.fraction).controlSize(.small) }
                }
                .tag(port)
            }
            .navigationSplitViewColumnWidth(min: 170, ideal: 200)
            .safeAreaInset(edge: .bottom) {
                Button { library.choose() } label: { Label("Add game", systemImage: "plus").frame(maxWidth: .infinity) }
                    .controlSize(.large).padding(12).disabled(library.adding != nil)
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
        .alert("Could not add the game", isPresented: Binding { library.problem != nil } set: { if !$0 { library.problem = nil } }) {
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
                Picker("Program", selection: Binding { port.settings.exe } set: { exe in Task { await port.look(program: exe) } }) {
                    ForEach(port.scan.programs, id: \.exe) { Text($0.exe).tag($0.exe) }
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
                    ForEach(port.scan.groups) { GroupRow(port: port, group: $0) }
                } header: {
                    Text("Files to translate")
                } footer: {
                    HStack {
                        Text("\(port.total) files, with the program").foregroundStyle(.secondary)
                        Spacer()
                        if port.looking { ProgressView().controlSize(.small) }
                        Button("Look again") { Task { await port.look() } }
                    }
                }
            }
            SteamSection(port: port)
            Section("Options") {
                TextField("Launch options", text: $port.settings.launch, prompt: Text("None"))
                if port.scan.bits == 32 {
                    Picker("Touch controls act as", selection: $port.settings.touch) {
                        Text("Xbox controller").tag("xinput")
                        Text("DirectInput gamepad").tag("dinput")
                        Text("Keyboard and mouse").tag("keyboard")
                    }
                    Toggle("Menu button sends Escape", isOn: $port.settings.menuEscape)
                }
                Toggle(isOn: $port.settings.externalData) {
                    Text("Keep the game files outside the app")
                    Text("The app asks for a zip of them once. Later builds are small and quick to install.")
                }
            }
        }
        .formStyle(.grouped)
        .disabled(port.building || port.looking)
        .safeAreaInset(edge: .bottom, spacing: 0) { BuildBar(port: port) }
        .navigationTitle(port.settings.title)
    }

    var kind: String {
        [port.scan.engine, "\(port.scan.bits)-bit", port.scan.bytes.formatted(.byteCount(style: .file))].filter { !$0.isEmpty }.joined(separator: ", ")
    }
}

struct GroupRow: View {
    var port: Port, group: FileGroup
    @State private var open = false

    var body: some View {
        let on = group.files.filter(port.isOn).count
        DisclosureGroup(isExpanded: $open) {
            ForEach(group.files) { FileRow(port: port, file: $0) }
        } label: {
            Toggle(isOn: Binding { on > 0 } set: { port.set(group, $0) }) {
                HStack(alignment: .firstTextBaseline) {
                    VStack(alignment: .leading) {
                        Text(group.title)
                        Text(group.detail).font(.callout).foregroundStyle(.secondary)
                    }
                    Spacer()
                    Text(on == group.files.count ? "\(on)" : "\(on) of \(group.files.count)").monospacedDigit().foregroundStyle(.secondary)
                }
            }
        }
    }
}

struct FileRow: View {
    var port: Port, file: GameFile
    var body: some View {
        Toggle(isOn: Binding { port.isOn(file) } set: { port.set(file, $0) }) {
            Text(file.name).help(file.path)
            if !note.isEmpty { Text(note) }
        }
        .toggleStyle(.checkbox)
    }
    var note: String {
        if file.own { return "Transplant's own version is used first" }
        if port.isOn(file) { return "" }
        let askers = file.askedBy.filter { a in a == (port.settings.exe as NSString).lastPathComponent.lowercased() || port.settings.files.contains { $0.lowercased() == a } }
        return askers.isEmpty ? "" : "\(askers.prefix(3).formatted()) asks for this when it starts"
    }
}

struct SteamSection: View {
    @Bindable var port: Port
    var body: some View {
        Section("Steam") {
            choice("none", "No Steam", "Transplant answers for Steam, without an account. Some games stop at their menu this way.")
            choice("account", "My Steam account", "Steam on this Mac confirms that you own the game while it builds. The app then plays offline.")
            if port.settings.steam == "account" {
                TextField("Steam App ID", value: $port.settings.steamAppID, format: .number.grouping(.never)).padding(.leading, 26)
            }
            choice("game", "The game's own Steam files", "Uses the steam_api.dll in the game folder as it is. Valve's original expects the Steam program, which an iPhone does not have.")
            if port.settings.steam == "game" {
                VStack(alignment: .leading, spacing: 8) {
                    ForEach(port.scan.steam.files) { f in
                        if f.id == "steam_api.dll" {
                            Label("\(f.path) will be translated", systemImage: "checkmark").foregroundStyle(.secondary)
                        } else {
                            Toggle(isOn: Binding { port.isOn(f) } set: { port.set(f, $0) }) {
                                Text(f.path)
                                Text("Part of the Steam program, not of a game. Left out unless you switch it on")
                            }.toggleStyle(.checkbox)
                        }
                    }
                }
                .padding(.leading, 26)
            }
        }
    }

    func choice(_ id: String, _ title: String, _ detail: String) -> some View {
        let why = port.scan.steam.choices[id] ?? ""
        return Button { port.settings.steam = id } label: {
            HStack(alignment: .firstTextBaseline, spacing: 10) {
                Image(systemName: port.settings.steam == id ? "largecircle.fill.circle" : "circle")
                    .foregroundStyle(port.settings.steam == id ? AnyShapeStyle(.tint) : AnyShapeStyle(.secondary))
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
        .accessibilityAddTraits(port.settings.steam == id ? .isSelected : [])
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
        .background(.bar)
    }

    @ViewBuilder var status: some View {
        if !port.problem.isEmpty { Label(port.problem, systemImage: "exclamationmark.triangle").foregroundStyle(.red) }
        switch port.phase {
        case .idle: EmptyView()
        case .building:
            ProgressView(value: port.fraction) { Text(port.words).lineLimit(1) }
        case .failed(let why):
            if why != port.problem { Label(why, systemImage: "exclamationmark.triangle").foregroundStyle(.red).textSelection(.enabled) }
        case .done(let f):
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Label(f.app.isEmpty ? "\((f.ipa as NSString).lastPathComponent) is ready to sign and install" : "The Mac app is ready", systemImage: "checkmark.circle")
                    if !f.steam.isEmpty { Text("Steam: \(f.steam)").font(.callout).foregroundStyle(.secondary) }
                    if !f.added.isEmpty { Text("Added to a copy of the game: \(f.added.formatted())").font(.callout).foregroundStyle(.secondary) }
                }
                Spacer()
                if !f.zip.isEmpty { Button("Show game zip") { NSWorkspace.shared.selectFile(f.zip, inFileViewerRootedAtPath: "") } }
                if f.app.isEmpty { Button("Show IPA") { NSWorkspace.shared.selectFile(f.ipa, inFileViewerRootedAtPath: "") } }
                else { Button("Open") { NSWorkspace.shared.open(URL(fileURLWithPath: f.app)) } }
            }
        }
    }
}

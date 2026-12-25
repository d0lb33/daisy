// Only in a test build (build.sh --test): opens a game, tries the choices, builds, and writes pictures of its own window.
//   TRANSPLANT_GAMES=<empty folder> SNAPSHOT_DIR=<folder> SNAPSHOT_GAME=<game folder> [SNAPSHOT_BUILD=mac|iphone] [SNAPSHOT_LAUNCHER=1]
//   TRANSPLANT_GAMES=<folder> SNAPSHOT_DIR=<folder> SNAPSHOT_OUTSIDE=<seconds to follow builds that something else starts>
import AppKit

@MainActor enum Snapshot {
    static func run(_ library: Library) async {
        let env = ProcessInfo.processInfo.environment
        guard let dir = env["SNAPSHOT_DIR"], let game = env["SNAPSHOT_GAME"] ?? env["SNAPSHOT_OUTSIDE"] else { return }
        func shot(_ name: String) async {
            try? await Task.sleep(for: .milliseconds(700))
            guard let view = NSApp.windows.first(where: { $0.isVisible && $0.contentView != nil })?.contentView?.superview,
                  let map = view.bitmapImageRepForCachingDisplay(in: view.bounds) else { print("no window for \(name)"); return }
            view.cacheDisplay(in: view.bounds, to: map)
            try? map.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: dir + "/" + name + ".png"))
        }
        if let seconds = env["SNAPSHOT_OUTSIDE"].flatMap(Int.init) {   // says every half second what the list shows, for builds started elsewhere
            var last = ""
            for _ in 0..<seconds * 2 {
                let now = library.ports.map { "\($0.settings.title) for \($0.target): \($0.phase), outside \($0.outside != nil), \($0.words), \($0.log.count) lines, last \($0.log.last ?? "")" }.joined(separator: "\n")
                if now != last { last = now; print(now, terminator: "\n\n"); fflush(stdout); await shot("outside-\(library.ports.first?.outside != nil ? "building" : "over")") }
                try? await Task.sleep(for: .milliseconds(500))
            }
            exit(0)
        }
        await shot("1-empty")
        let adding = Task { await library.add(URL(fileURLWithPath: game)) }
        await shot("2-looking")
        await adding.value
        guard let port = library.selected else { print("FAILED \(library.problem ?? "")"); exit(1) }
        await shot("3-found")
        func tables(_ v: NSView) -> [NSTableView] { (v as? NSTableView).map { [$0] } ?? v.subviews.flatMap(tables) }
        func words(_ e: Any?, _ depth: Int = 0) -> [String] {
            guard depth < 12, let e = e as? NSAccessibilityProtocol else { return [] }
            return [e.accessibilityValue() as? String, e.accessibilityLabel()].compactMap { $0 }.filter { !$0.isEmpty }
                + (e.accessibilityChildren() ?? []).flatMap { words($0, depth + 1) }
        }
        for t in NSApp.windows.compactMap(\.contentView).flatMap(tables) {   // the sidebar's material hides it in a picture
            print("list: \(t.numberOfRows) rows, selected \(t.selectedRow), \(Set(words(t)).sorted()), frame \(t.frame)")
        }
        NSApp.windows.first { $0.isVisible }?.setContentSize(NSSize(width: 920, height: 1500))
        await shot("4-whole")
        func scrolls(_ v: NSView) -> [NSScrollView] { (v as? NSScrollView).map { [$0] } ?? v.subviews.flatMap(scrolls) }
        let form = NSApp.windows.compactMap(\.contentView).flatMap(scrolls).max { $0.frame.width < $1.frame.width }
        if let form, let page = form.documentView { page.scroll(NSPoint(x: 0, y: page.isFlipped ? page.bounds.height : 0)) }
        port.settings.gameFiles = env["SNAPSHOT_FILES"] ?? "blocks"
        await shot("4-end")
        form?.documentView?.scroll(.zero)
        port.settings.steam = "account"; await shot("5-account")
        port.settings.steam = "game"; await shot("6-own-files")
        if env["SNAPSHOT_LAUNCHER"] != nil {
            func state(_ what: String) { print("\(what): starts with \(port.launcher), then \(port.settings.exe), files \(port.settings.launcherFiles ?? []), \(port.total) in all \(port.problem)") }
            port.settings.steam = "none"
            print("offer: \(String(describing: port.offer))")
            await port.look(program: "launcher.exe"); print("offer for the launcher itself: \(String(describing: port.offer))"); await shot("6-offer")
            await port.start(with: "launcher.exe"); state("set"); await shot("6-launcher")
            await port.look(program: "bin/child.exe"); state("another game")
            await port.look(skip: true); state("skipped"); await shot("6-skipped")
            await port.look(skip: false); state("not skipped")
        }
        if let g = port.scan.groups.first(where: { $0.id == "tools" }) { port.set(g, true) }
        let named = port.settings.title
        port.settings.title = " "; try? await Task.sleep(for: .seconds(1)); await shot("7-problem")
        port.settings.title = named
        if let target = env["SNAPSHOT_BUILD"] {
            port.target = target
            let building = Task { await port.build() }
            try? await Task.sleep(for: .seconds(2))
            await shot("8-building")
            await building.value
            await shot("9-finished")
            print("phase \(port.phase)")
            try? await Task.sleep(for: .seconds(2.5))      // it is not shown again as a build from outside
            print("later \(port.phase), outside \(port.outside != nil)")
        }
        if let file = env["SNAPSHOT_ADD"] {
            print("missing: \(port.missing.map(\.name)), added: \(port.added.map(\.name))")
            await port.addMissing(from: URL(fileURLWithPath: file))
            print("after \(file): missing \(port.missing.map(\.name)), added \(port.added.map { $0.name + " from " + $0.source }) \(port.problem)"); await shot("9-added")
        }
        if env["SNAPSHOT_WHY"] != nil { await port.findOut(); print("ending: \(String(describing: port.ending)) \(port.problem)"); await shot("9-why") }
        if let zip = env["SNAPSHOT_EXPORT"] { print("exported: \(await port.export(to: URL(fileURLWithPath: zip))) \(port.problem)") }
        if env["SNAPSHOT_REMOVE"] != nil {
            let disk = FileManager.default, place = port.place.path
            func state(_ what: String) { print("\(what): listed \(library.ports.count), settings \(disk.fileExists(atPath: place + "/port.json")), on list \(disk.fileExists(atPath: place + "/scan.json")), game \(disk.fileExists(atPath: game + "/loader-test.exe"))") }
            port.settings.launch = "-kept"
            _ = await port.save(); state("before")
            await library.remove(port, trash: false); state("removed")
            await library.add(URL(fileURLWithPath: game)); try? await Task.sleep(for: .seconds(1)); state("added again")
            guard let again = library.selected else { print("FAILED"); exit(1) }
            print("launch options: \(again.settings.launch)")
            again.settings.launch = "-late"   // a save that is waiting must not bring the folder back
            await library.remove(again, trash: true); try? await Task.sleep(for: .seconds(1)); state("trashed")
        }
        try? await Task.sleep(for: .seconds(1))
        exit(0)
    }
}

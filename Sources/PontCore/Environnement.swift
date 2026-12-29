import CryptoKit
import Foundation

public struct Erreur: LocalizedError {
    public let message: String
    public init(_ m: String) { message = m }
    public var errorDescription: String? { message }
}

/// L'environnement Windows : Wine, le faux disque C:, et de quoi y lancer des programmes.
public final class Environnement {
    // Wine pour Mac, compilé par Gcenx (github.com/Gcenx/macOS_Wine_builds). Empreinte vérifiée avant l'installation.
    public static let versionWine = "11.23"
    static let adresseWine = URL(string: "https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.23/wine-devel-11.23-macos-x64.tar.xz")!
    // si le fichier est pas exactement celui la on linstalle pas, on prend pas de risque
    static let empreinteWine = "65b8b5c9a3efce2c9048e3f1210d2e16800266fd641b4ed608a74332fad23a40"

    public let racine: URL
    public let dossierPlugins: URL
    let ressources: URL
    let fm = FileManager.default
    public var journal: (String) -> Void = { _ in }

    public init(ressources: URL) {
        let env = ProcessInfo.processInfo.environment
        let maison = FileManager.default.homeDirectoryForCurrentUser
        // le dossier sappelle encore PontVST (lancien nom), faut pas changer sinon les projets FL retrouvent plus les plugins
        racine = env["PONT_DOSSIER"].map { URL(fileURLWithPath: $0) }
            ?? maison.appendingPathComponent("Library/Application Support/PontVST")
        dossierPlugins = env["PONT_CLAP"].map { URL(fileURLWithPath: $0) }
            ?? maison.appendingPathComponent("Library/Audio/Plug-Ins/CLAP/PontVST")
        self.ressources = ressources
    }

    var dossierWine: URL { racine.appendingPathComponent("wine-" + Self.versionWine) }
    public var wine: URL { dossierWine.appendingPathComponent("Wine Devel.app/Contents/Resources/wine/bin/wine") }
    var wineserver: URL { wine.deletingLastPathComponent().appendingPathComponent("wineserver") }
    public var prefixe: URL { racine.appendingPathComponent("Windows") }
    public var disqueC: URL { prefixe.appendingPathComponent("drive_c") }
    var dossierPont: URL { disqueC.appendingPathComponent("pont") }
    public var sauvegardes: URL { racine.appendingPathComponent("Sauvegardes") }

    public var pret: Bool {
        fm.isExecutableFile(atPath: wine.path) && fm.fileExists(atPath: dossierPont.appendingPathComponent("vst2bridge-host64.exe").path)
    }

    // MARK: Préparation

    // sans rosetta ya rien qui marche sur les mac M1 M2 M3 etc
    /// Sur un Mac ARM, Wine a besoin de Rosetta.
    public static var rosettaManque: Bool {
        #if arch(arm64)
        return ((try? lancer(URL(fileURLWithPath: "/usr/bin/arch"), ["-x86_64", "/usr/bin/true"]).code) ?? 1) != 0
        #else
        return false
        #endif
    }

    public func preparer(progres: @escaping (Double) -> Void = { _ in }) throws {
        if Self.rosettaManque { throw Erreur("Rosetta n'est pas installé. Dans le Terminal : softwareupdate --install-rosetta") }
        try fm.createDirectory(at: racine, withIntermediateDirectories: true)
        if !fm.isExecutableFile(atPath: wine.path) { try installerWine(progres) }
        journal("Création de l'environnement Windows…")
        let r = try executerWine(["wineboot", "--init"])
        try attendreWine()
        guard fm.fileExists(atPath: disqueC.path) else { throw Erreur("Wine n'a pas créé l'environnement (code \(r.code)). \(r.sortie.suffix(400))") }
        try isoler()
        try copierAides()
        journal("Environnement prêt.")
    }

    // ca telecharge wine tout seul, ya rien a faire a part attendre un peu
    private func installerWine(_ progres: @escaping (Double) -> Void) throws {
        journal("Téléchargement de Wine \(Self.versionWine) (226 Mo)…")
        let archive = racine.appendingPathComponent("wine.tar.xz")
        try? fm.removeItem(at: archive)
        try Telechargement(progres).recuperer(Self.adresseWine, vers: archive)
        defer { try? fm.removeItem(at: archive) }
        journal("Vérification…")
        guard try Self.empreinte(archive) == Self.empreinteWine else {
            throw Erreur("Le fichier de Wine n'est pas celui attendu. Il a été supprimé, réessaie.")
        }
        let provisoire = racine.appendingPathComponent("wine-provisoire")
        try? fm.removeItem(at: provisoire)
        try fm.createDirectory(at: provisoire, withIntermediateDirectories: true)
        let r = try Self.lancer(URL(fileURLWithPath: "/usr/bin/tar"), ["-xf", archive.path, "-C", provisoire.path])
        guard r.code == 0 else { throw Erreur("Décompression de Wine impossible : \(r.sortie.suffix(300))") }
        try? fm.removeItem(at: dossierWine)
        try fm.moveItem(at: provisoire, to: dossierWine)
        guard fm.isExecutableFile(atPath: wine.path) else { throw Erreur("Wine est incomplet.") }
    }

    static func empreinte(_ f: URL) throws -> String {
        let h = try FileHandle(forReadingFrom: f)
        defer { try? h.close() }
        var s = SHA256()
        while let bloc = try h.read(upToCount: 4 << 20), !bloc.isEmpty { s.update(data: bloc) }
        return s.finalize().map { String(format: "%02x", $0) }.joined()
    }

    // comme ca un plugin windows va pas fouiller dans tes documents sans faire expres
    /// Retire les raccourcis que Wine crée vers le Mac : le lecteur Z: (tout le disque) et Documents, Bureau, etc.
    /// Ça évite les accès par erreur ; ce n'est pas une protection contre un programme malveillant.
    func isoler() throws {
        let lecteurs = prefixe.appendingPathComponent("dosdevices")
        for nom in (try? fm.contentsOfDirectory(atPath: lecteurs.path)) ?? [] where nom.contains(":") && nom.lowercased() != "c:" {
            try fm.removeItem(at: lecteurs.appendingPathComponent(nom))
        }
        let utilisateurs = disqueC.appendingPathComponent("users")
        for u in (try? fm.contentsOfDirectory(atPath: utilisateurs.path)) ?? [] {
            let dossier = utilisateurs.appendingPathComponent(u)
            for nom in (try? fm.contentsOfDirectory(atPath: dossier.path)) ?? [] {
                let f = dossier.appendingPathComponent(nom)
                guard (try? fm.destinationOfSymbolicLink(atPath: f.path)) != nil else { continue }
                try fm.removeItem(at: f)                      // le lien seulement, jamais le dossier du Mac
                try fm.createDirectory(at: f, withIntermediateDirectories: true)
            }
        }
    }

    func copierAides() throws {
        try fm.createDirectory(at: dossierPont.appendingPathComponent("tmp"), withIntermediateDirectories: true)
        for nom in ["vst2bridge-host32.exe", "vst2bridge-host64.exe", "pont-natif.dylib"] {
            let cible = dossierPont.appendingPathComponent(nom)
            try? fm.removeItem(at: cible)
            try fm.copyItem(at: ressources.appendingPathComponent(nom), to: cible)
        }
    }

    // MARK: Lancer des programmes

    @discardableResult
    public func executerWine(_ arguments: [String], dossier: URL? = nil) throws -> (code: Int32, sortie: String) {
        try Self.lancer(wine, arguments, dossier: dossier, environnement: variables)
    }

    /// Installe les composants Windows courants dans le préfixe privé de PontVST.
    /// Winetricks et ses outils d'extraction sont fournis par Homebrew sur le Mac.
    public func installerComposantsCompatibilite() throws {
        guard pret else { throw Erreur("Crée d'abord l'environnement Windows.") }

        guard let winetricks = trouverCommande("winetricks") else {
            throw Erreur("Winetricks n'est pas installé. Ouvre Terminal et exécute : brew install winetricks")
        }
        guard trouverCommande("cabextract") != nil else {
            throw Erreur("Il manque cabextract. Ouvre Terminal et exécute : brew install cabextract")
        }

        journal("Installation des composants Windows : Visual C++ 6, Visual C++ 2015–2022 et polices…")

        var e = variables
        let chemins = [wine.deletingLastPathComponent().path,
                       "/opt/homebrew/bin", "/usr/local/bin",
                       "/opt/homebrew/sbin", "/usr/local/sbin",
                       "/usr/bin", "/bin"]
        e["PATH"] = (chemins + (e["PATH"] ?? "").split(separator: ":").map(String.init))
            .filter { !$0.isEmpty }.joined(separator: ":")
        // Force Winetricks à utiliser le Wine et le wineserver embarqués par PontVST,
        // plutôt qu'une autre installation de Wine éventuellement présente sur le Mac.
        e["WINE"] = wine.path
        e["WINESERVER"] = wineserver.path
        e["WINEPREFIX"] = prefixe.path

        let r = try Self.lancer(URL(fileURLWithPath: "/bin/bash"),
                                [winetricks.path, "-q", "vcrun6sp6", "vcrun2022", "corefonts"],
                                environnement: e)
        guard r.code == 0 else {
            let detail = r.sortie.trimmingCharacters(in: .whitespacesAndNewlines).suffix(700)
            throw Erreur("L'installation des composants a échoué (code \(r.code)). \(detail)")
        }
        journal("Composants Windows installés.")
    }

    private func trouverCommande(_ nom: String) -> URL? {
        let systemPath = ProcessInfo.processInfo.environment["PATH"] ?? ""
        let dossiers = ["/opt/homebrew/bin", "/usr/local/bin", "/opt/homebrew/sbin",
                        "/usr/local/sbin", "/usr/bin", "/bin"] + systemPath.split(separator: ":").map(String.init)
        for dossier in dossiers {
            let candidat = URL(fileURLWithPath: dossier, isDirectory: true).appendingPathComponent(nom)
            if fm.isExecutableFile(atPath: candidat.path) { return candidat }
        }
        return nil
    }

    private var variables: [String: String] {
        var e = ProcessInfo.processInfo.environment
        e["WINEPREFIX"] = prefixe.path
        e["WINEDEBUG"] = e["WINEDEBUG"] ?? "-all"
        e["WINEDLLOVERRIDES"] = "winemenubuilder.exe=d"       // pas de raccourcis Windows semés dans le Mac
        return e
    }

    func attendreWine() throws { _ = try Self.lancer(wineserver, ["-w"], environnement: variables) }
    public func arreterWine() throws { _ = try Self.lancer(wineserver, ["-k"], environnement: variables) }

    static func lancer(_ programme: URL, _ arguments: [String], dossier: URL? = nil,
                       environnement: [String: String]? = nil) throws -> (code: Int32, sortie: String) {
        // la sortie va dans un fichier : un programme laissé en fond garderait un tuyau ouvert et bloquerait l'appli
        let f = FileManager.default.temporaryDirectory.appendingPathComponent("pont-" + UUID().uuidString)
        FileManager.default.createFile(atPath: f.path, contents: nil)
        defer { try? FileManager.default.removeItem(at: f) }
        let h = try FileHandle(forWritingTo: f)
        defer { try? h.close() }
        let p = Process()
        p.executableURL = programme
        p.arguments = arguments
        if let d = dossier { p.currentDirectoryURL = d }
        if let e = environnement { p.environment = e }
        p.standardInput = FileHandle.nullDevice
        p.standardOutput = h
        p.standardError = h
        try p.run()
        p.waitUntilExit()
        return (p.terminationStatus, (try? String(decoding: Data(contentsOf: f), as: UTF8.self)) ?? "")
    }

    // cest ici que ca trie : installeur, plugin tout seul ou dossier entier
    /// Un .exe, un .msi, un .dll ou un dossier glissé dans l'appli.
    public func ajouter(_ source: URL) throws {
        guard pret else { throw Erreur("L'environnement Windows n'est pas encore prêt.") }
        try isoler()
        var estDossier: ObjCBool = false
        guard fm.fileExists(atPath: source.path, isDirectory: &estDossier) else { throw Erreur("Fichier introuvable : \(source.lastPathComponent)") }
        if (estDossier.boolValue || source.pathExtension.lowercased() == "iso") && Self.contientISO(source) {
            throw Erreur("Image ISO détectée. Ouvre-la dans le Finder et sélectionne directement le fichier .exe ou .msi du disque.")
        }
        if estDossier.boolValue { try ajouterDossier(source); return }
        switch source.pathExtension.lowercased() {
        case "exe", "msi": try installer(source)
        case "dll":
            guard let info = FichierWindows(url: source), info.estVST2 else {
                throw Erreur("\(source.lastPathComponent) n'est pas un plugin VST2. S'il va avec un plugin, glisse le dossier entier.")
            }
            let dossier = try nouveauDossier(source.deletingPathExtension().lastPathComponent)
            try fm.copyItem(at: source, to: dossier.appendingPathComponent(source.lastPathComponent))
            journal("\(source.lastPathComponent) copié.")
        case "vst3": throw Erreur("Les plugins VST3 ne sont pas encore gérés. Prends la version VST2 (.dll) si elle existe.")
        default: throw Erreur("\(source.lastPathComponent) : glisse un .exe, un .msi, un .dll ou un dossier.")
        }
    }

    // si le nom est deja pris ca met un 2, on ecrase jamais rien
    private func nouveauDossier(_ nom: String) throws -> URL {
        let base = disqueC.appendingPathComponent("Program Files/VSTPlugins")
        var d = base.appendingPathComponent(nom), n = 2
        while fm.fileExists(atPath: d.path) { d = base.appendingPathComponent("\(nom) \(n)"); n += 1 }
        try fm.createDirectory(at: d, withIntermediateDirectories: true)
        return d
    }

    public static func contientISO(_ source: URL) -> Bool {
        if source.pathExtension.lowercased() == "iso" { return true }
        let voisins = (try? FileManager.default.contentsOfDirectory(at: source, includingPropertiesForKeys: nil)) ?? []
        return voisins.contains { $0.pathExtension.lowercased() == "iso" }
    }

    private func ajouterDossier(_ source: URL) throws {
        let fichiers = (fm.enumerator(at: source, includingPropertiesForKeys: nil)?.allObjects as? [URL]) ?? []
        if fichiers.contains(where: { $0.pathExtension.lowercased() == "dll" && FichierWindows(url: $0)?.estVST2 == true }) {
            let d = try nouveauDossier(source.lastPathComponent)
            try fm.removeItem(at: d)
            try fm.copyItem(at: source, to: d)
            journal("Dossier \(source.lastPathComponent) copié.")
            return
        }
        let programmes = fichiers.filter { ["exe", "msi"].contains($0.pathExtension.lowercased()) }
        let installeurs = programmes.filter { let n = $0.lastPathComponent.lowercased(); return n.contains("setup") || n.contains("install") }
        guard let choix = programmes.count == 1 ? programmes[0] : (installeurs.count == 1 ? installeurs[0] : nil) else {
            throw Erreur(programmes.isEmpty ? "Aucun plugin VST2 ni installeur dans ce dossier." : "Plusieurs programmes dans ce dossier : glisse directement le bon.")
        }
        try installer(choix, avecDossier: source)
    }

    private func installer(_ source: URL, avecDossier: URL? = nil) throws {
        let depot = dossierPont.appendingPathComponent("installeurs/" + UUID().uuidString)
        try fm.createDirectory(at: depot, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: depot) }
        var programme = depot.appendingPathComponent(source.lastPathComponent)
        if let d = avecDossier {
            let copie = depot.appendingPathComponent(d.lastPathComponent)
            try fm.copyItem(at: d, to: copie)
            let relatif = source.standardizedFileURL.path.dropFirst(d.standardizedFileURL.path.count + 1)
            programme = copie.appendingPathComponent(String(relatif))
        } else {
            try fm.copyItem(at: source, to: programme)
            // les gros installeurs ont leurs données à côté : Setup.exe, Setup-1.bin, Setup-2.bin…
            let debut = source.deletingPathExtension().lastPathComponent.lowercased()
            let voisins = (try? fm.contentsOfDirectory(at: source.deletingLastPathComponent(), includingPropertiesForKeys: nil)) ?? []
            for v in voisins where Self.annexe(v, debut: debut) {
                guard (try v.resourceValues(forKeys: [.isSymbolicLinkKey])).isSymbolicLink != true else { continue }
                try fm.copyItem(at: v, to: depot.appendingPathComponent(v.lastPathComponent))
            }
        }
        journal("\(source.lastPathComponent) est ouvert : termine l'installation dans sa fenêtre.")
        let cible = cheminWindows(programme)
        let arguments = programme.pathExtension.lowercased() == "msi" ? ["msiexec", "/i", cible] : [cible]
        var env = variables
        env["WINEDEBUG"] = "-all,err+all"
        let r = try Self.lancer(wine, arguments, dossier: programme.deletingLastPathComponent(), environnement: env)
        if r.code != 0 {
            let lignes = r.sortie.split(separator: "\n").filter { !$0.contains("winemenubuilder") }
            let detail = lignes.suffix(3).map { String($0.prefix(240)) }.joined(separator: "\n")
            throw Erreur("\(source.lastPathComponent) s’est arrêté avec le code \(r.code).\n\(detail)")
        }
        journal("\(source.lastPathComponent) terminé.")
    }

    // les gros installeurs ont des fichiers a coté, sans eux ca plante
    static func annexe(_ fichier: URL, debut: String) -> Bool {
        let nom = fichier.lastPathComponent.lowercased()
        if nom == "installer data" { return true }
        if nom == debut + ".exe.config" { return true }
        return ["bin", "cab"].contains(fichier.pathExtension.lowercased()) &&
            (nom.hasPrefix(debut) || nom == "data1.cab")
    }

    func cheminWindows(_ f: URL) -> String {
        "C:" + f.path.dropFirst(disqueC.path.count).replacingOccurrences(of: "/", with: "\\")
    }

    // MARK: Programmes installés (raccourcis du menu Démarrer)

    public struct Programme: Identifiable, Hashable {
        public let url: URL
        public var id: URL { url }
        public var nom: String { url.deletingPathExtension().lastPathComponent }
    }

    public func programmes() -> [Programme] {
        let fin = "Microsoft/Windows/Start Menu"
        var menus = [disqueC.appendingPathComponent("ProgramData/" + fin)]
        let utilisateurs = disqueC.appendingPathComponent("users")
        for u in (try? fm.contentsOfDirectory(atPath: utilisateurs.path)) ?? [] {
            menus.append(utilisateurs.appendingPathComponent(u + "/AppData/Roaming/" + fin))
        }
        var r: [Programme] = []
        for m in menus {
            let fichiers = (fm.enumerator(at: m, includingPropertiesForKeys: nil)?.allObjects as? [URL]) ?? []
            r += fichiers.filter { $0.pathExtension.lowercased() == "lnk" }.map { Programme(url: $0) }
        }
        return r.sorted { $0.nom.localizedCaseInsensitiveCompare($1.nom) == .orderedAscending }
    }

    public func ouvrir(_ p: Programme) throws {
        try isoler()
        let r = try executerWine(["start", "/wait", cheminWindows(p.url)])
        if r.code != 0 { journal("\(p.nom) s'est arrêté avec le code \(r.code).") }
    }

    // MARK: Sauvegarde

    // fais une sauvegarde avant de tester des trucs chelous stp
    public func sauvegarder() throws -> URL {
        try arreterWine()
        try fm.createDirectory(at: sauvegardes, withIntermediateDirectories: true)
        let f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX")
        f.dateFormat = "yyyy-MM-dd HH-mm-ss"
        let cible = sauvegardes.appendingPathComponent(f.string(from: Date()))
        try fm.copyItem(at: prefixe, to: cible)               // sur un disque APFS, presque instantané et sans doubler la place
        return cible
    }

    public func listeSauvegardes() -> [URL] {
        ((try? fm.contentsOfDirectory(at: sauvegardes, includingPropertiesForKeys: nil, options: .skipsHiddenFiles)) ?? [])
            .sorted { $0.lastPathComponent > $1.lastPathComponent }
    }

    /// Remet une sauvegarde ; l'environnement actuel va à la Corbeille.
    public func restaurer(_ s: URL) throws {
        try arreterWine()
        let copie = racine.appendingPathComponent("Windows-restauration")
        try? fm.removeItem(at: copie)
        try fm.copyItem(at: s, to: copie)
        if fm.fileExists(atPath: prefixe.path) { try fm.trashItem(at: prefixe, resultingItemURL: nil) }
        try fm.moveItem(at: copie, to: prefixe)
        try copierAides()
    }

    // on repart de zero, lancien va a la corbeille donc c rattrapable
    public func remettreAZero() throws {
        try arreterWine()
        if fm.fileExists(atPath: prefixe.path) { try fm.trashItem(at: prefixe, resultingItemURL: nil) }
        try preparer()
    }
}

/// Téléchargement avec progression, attendu par le fil appelant.
final class Telechargement: NSObject, URLSessionDownloadDelegate {
    private let progres: (Double) -> Void
    private let fini = DispatchSemaphore(value: 0)
    private var cible: URL?
    private var erreur: Error?

    init(_ p: @escaping (Double) -> Void) { progres = p }

    func recuperer(_ u: URL, vers f: URL) throws {
        cible = f
        let s = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)
        s.downloadTask(with: u).resume()
        fini.wait()
        s.finishTasksAndInvalidate()
        if let e = erreur { throw e }
    }

    func urlSession(_ s: URLSession, downloadTask t: URLSessionDownloadTask, didWriteData: Int64, totalBytesWritten n: Int64, totalBytesExpectedToWrite total: Int64) {
        if total > 0 { progres(Double(n) / Double(total)) }
    }

    func urlSession(_ s: URLSession, downloadTask t: URLSessionDownloadTask, didFinishDownloadingTo f: URL) {
        let code = (t.response as? HTTPURLResponse)?.statusCode ?? 0
        guard code == 200, let c = cible else { erreur = Erreur("Téléchargement refusé (code \(code))."); return }
        do { try FileManager.default.moveItem(at: f, to: c) } catch { erreur = error }
    }

    func urlSession(_ s: URLSession, task: URLSessionTask, didCompleteWithError e: Error?) {
        if let e = e { erreur = e }
        fini.signal()
    }
}

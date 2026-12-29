import Foundation

public struct PluginWindows: Identifiable, Hashable {
    public let dll: URL
    public let bits: Int
    public let nom: String        // unique : c'est aussi le nom du plugin Mac
    public var pontCree: Bool
    public var id: URL { dll }
}

extension Environnement {
    // cherche tous les VST2 dans le faux disque C
    /// Les plugins VST2 présents sur le disque C:.
    public func plugins() -> [PluginWindows] {
        let ignores = ["windows", "pont"]
        var trouves: [(URL, Int)] = []
        for d in (try? fm.contentsOfDirectory(at: disqueC, includingPropertiesForKeys: nil)) ?? []
        where !ignores.contains(d.lastPathComponent.lowercased()) {
            let fichiers = (fm.enumerator(at: d, includingPropertiesForKeys: nil)?.allObjects as? [URL]) ?? []
            for f in fichiers where f.pathExtension.lowercased() == "dll" {
                if let i = FichierWindows(url: f), i.estVST2 { trouves.append((f.standardizedFileURL, i.bits)) }
            }
        }
        trouves.sort { $0.0.path < $1.0.path }
        return Self.nommer(trouves).map { PluginWindows(dll: $0.0, bits: $0.1, nom: $0.2, pontCree: reglages($0.2)?["dll"] == $0.0.path) }
    }

    // si ya le meme plugin en 32 et 64 bits faut deux noms sinon FL se melange
    /// Deux plugins du même nom (32 et 64 bits, souvent) doivent donner deux plugins Mac différents.
    static func nommer(_ l: [(URL, Int)]) -> [(URL, Int, String)] {
        var pris = Set<String>()
        let doubles = Dictionary(grouping: l) { $0.0.deletingPathExtension().lastPathComponent.lowercased() }.filter { $0.value.count > 1 }.keys
        return l.map { f, bits in
            let base = f.deletingPathExtension().lastPathComponent
            var nom = doubles.contains(base.lowercased()) ? "\(base) (\(bits) bits)" : base
            var n = 2
            while !pris.insert(nom.lowercased()).inserted { nom = "\(base) (\(bits) bits) \(n)"; n += 1 }
            return (f, bits, nom)
        }
    }

    func paquet(_ nom: String) -> URL { dossierPlugins.appendingPathComponent(nom + ".clap") }

    func reglages(_ nom: String) -> [String: String]? {
        guard let t = try? String(contentsOf: paquet(nom).appendingPathComponent("Contents/Resources/pont.conf"), encoding: .utf8) else { return nil }
        var r: [String: String] = [:]
        for ligne in t.split(separator: "\n") {
            let m = ligne.split(separator: "=", maxSplits: 1)
            if m.count == 2 { r[String(m[0])] = String(m[1]) }
        }
        return r
    }

    /// Crée le plugin Mac (CLAP) qui fait tourner ce plugin Windows.
    @discardableResult
    public func creerPont(_ p: PluginWindows) throws -> URL {
        let cible = paquet(p.nom)
        if fm.fileExists(atPath: cible.path) && reglages(p.nom) == nil {
            throw Erreur("\(cible.lastPathComponent) existe déjà et n'a pas été créé par Bridge2Mac.")
        }
        let c = cible.appendingPathComponent("Contents")
        try? fm.removeItem(at: cible)
        for d in ["MacOS", "Resources"] { try fm.createDirectory(at: c.appendingPathComponent(d), withIntermediateDirectories: true) }
        let binaire = c.appendingPathComponent("MacOS/" + p.nom)
        try fm.copyItem(at: ressources.appendingPathComponent("vst2bridge-macos"), to: binaire)
        try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: binaire.path)
        let conf = ["dll=" + p.dll.path, "helpers=" + dossierPont.path, "wine=" + wine.path, "prefix=" + prefixe.path]
        try (conf.joined(separator: "\n") + "\n").write(to: c.appendingPathComponent("Resources/pont.conf"), atomically: true, encoding: .utf8)
        let ident = String(p.nom.unicodeScalars.map { $0.isASCII && (CharacterSet.alphanumerics.contains($0)) ? Character($0) : "-" })
        let info: [String: Any] = [
            "CFBundleName": p.nom, "CFBundleExecutable": p.nom, "CFBundleIdentifier": "local.pontvst.plugin." + ident,
            "CFBundlePackageType": "BNDL", "CFBundleVersion": "1.0", "CFBundleShortVersionString": "1.0", "LSMinimumSystemVersion": "12.0",
        ]
        try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0).write(to: c.appendingPathComponent("Info.plist"))
        let r = try Self.lancer(URL(fileURLWithPath: "/usr/bin/codesign"), ["--force", "--sign", "-", cible.path])
        guard r.code == 0 else { throw Erreur("Signature de \(p.nom) impossible : \(r.sortie)") }
        return cible
    }

    // ca enleve juste le plugin de FL, le vrai plugin windows bouge pas
    /// Retire le plugin Mac ; le plugin Windows reste installé.
    public func retirerPont(_ p: PluginWindows) throws {
        guard reglages(p.nom) != nil else { return }
        try fm.removeItem(at: paquet(p.nom))
    }
}

extension Environnement {
    // pour voir si le plugin souvre sans lancer FL, bien pratique qd ca marche pas
    /// Ouvre le VST2 dans un processus Windows indépendant. Ne crée aucun CLAP.
    public func tester(_ plugin: PluginWindows, controle: Bool = false) throws {
        guard pret, [32,64].contains(plugin.bits),
              plugin.dll.resolvingSymlinksInPath().path.hasPrefix(disqueC.resolvingSymlinksInPath().path + "/"),
              let info = FichierWindows(url: plugin.dll), info.estVST2, info.bits == plugin.bits
        else { throw Erreur("VST2 indisponible. Relis la liste des plug-ins.") }
        try isoler()
        let nom = "preview\(plugin.bits).exe"
        let dossier = dossierPont.appendingPathComponent("tmp/" + UUID().uuidString)
        try fm.createDirectory(at: dossier, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: dossier) }
        let lecteur = dossier.appendingPathComponent(nom)
        try fm.copyItem(at: ressources.appendingPathComponent(nom), to: lecteur)
        journal("Test de \(plugin.nom) en cours. Ferme sa fenêtre pour terminer.")
        var args = [cheminWindows(lecteur), cheminWindows(plugin.dll)]
        if controle { args.append("--smoke") }
        let r = try executerWine(args, dossier: plugin.dll.deletingLastPathComponent())
        let motif: String
        switch r.code {
        case 0:
            journal(controle ? String(r.sortie.suffix(100)) : "Test de \(plugin.nom) terminé.")
            return
        case 11: motif = "Chargement impossible. Vérifie les dépendances du plug-in."
        case 12: motif = "Point d’entrée VST2 introuvable."
        case 13: motif = "Le plug-in a refusé de démarrer. Vérifie son message et sa licence."
        case 14: motif = "Nombre de canaux audio non pris en charge."
        case 15: motif = "Impossible d’ouvrir la fenêtre."
        default: motif = "Le lecteur de test s’est arrêté (code \(r.code))."
        }
        throw Erreur("\(plugin.nom) — \(motif)")
    }
}

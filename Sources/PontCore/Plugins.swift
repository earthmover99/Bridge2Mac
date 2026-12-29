import Foundation

public struct PluginWindows: Identifiable, Hashable {
	public let dll: URL
	public let bits: Int
	public let nom: String  // unique, c aussi le nom du plugin sur mac
	public var pontCree: Bool
	public var id: URL { dll }
}

extension Environnement {
	// cherche tous les VST2 dans le faux disque C
	public func plugins() -> [PluginWindows] {
		let ignores = ["windows", "pont"]
		var trouves: [(URL, Int)] = []
		for d in (try? fm.contentsOfDirectory(at: disqueC, includingPropertiesForKeys: nil)) ?? []
		where !ignores.contains(d.lastPathComponent.lowercased()) {
			let fichiers =
				(fm.enumerator(at: d, includingPropertiesForKeys: nil)?.allObjects as? [URL]) ?? []
			for f in fichiers where f.pathExtension.lowercased() == "dll" {
				if let i = FichierWindows(url: f), i.estVST2 {
					trouves.append((f.standardizedFileURL, i.bits))
				}
			}
		}
		trouves.sort { $0.0.path < $1.0.path }
		var existants = [String: String]()
		var reserves = Set<String>()
		for f in ((try? fm.contentsOfDirectory(at: dossierPlugins, includingPropertiesForKeys: nil)) ?? [])
		where f.pathExtension == "clap" {
			let nom = f.deletingPathExtension().lastPathComponent
			reserves.insert(nom.lowercased())
			if let dll = reglages(nom)?["dll"] { existants[dll] = nom }
		}
		return Self.nommer(trouves, existants: existants, reserves: reserves).map {
			PluginWindows(
				dll: $0.0,
				bits: $0.1,
				nom: $0.2,
				pontCree: reglages($0.2)?["dll"] == $0.0.path
			)
		}
	}

	// si ya le meme plugin en 32 et 64 bits faut deux noms sinon FL se melange
	static func nommer(
		_ l: [(URL, Int)], existants: [String: String] = [:],
		reserves: Set<String> = []
	) -> [(URL, Int, String)] {
		var pris = Set(existants.values.map { $0.lowercased() })
		pris.formUnion(reserves)
		let doubles = Dictionary(grouping: l) {
			$0.0.deletingPathExtension().lastPathComponent.lowercased()
		}.filter { $0.value.count > 1 }.keys
		return l.map { f, bits in
			if let nom = existants[f.path] { return (f, bits, nom) }
			let base = f.deletingPathExtension().lastPathComponent
			var nom = base
			if doubles.contains(base.lowercased()) || !pris.insert(base.lowercased()).inserted {
				nom = "\(base) (\(bits) bits)"
				var n = 2
				while !pris.insert(nom.lowercased()).inserted {
					nom = "\(base) (\(bits) bits) \(n)"
					n += 1
				}
			}
			return (f, bits, nom)
		}
	}

	func paquet(_ nom: String) -> URL {
		dossierPlugins.appendingPathComponent(nom + ".clap")
	}

	func reglages(_ nom: String) -> [String: String]? {
		guard
			let t = try? String(
				contentsOf: paquet(nom).appendingPathComponent("Contents/Resources/pont.conf"),
				encoding: .utf8
			)
		else {
			return nil
		}
		var r: [String: String] = [:]
		for ligne in t.split(separator: "\n") {
			let m = ligne.split(separator: "=", maxSplits: 1)
			if m.count == 2 {
				r[String(m[0])] = String(m[1])
			}
		}
		return r
	}

	// fabrique le plugin mac (CLAP) qui fait tourner le plugin windows
	@discardableResult
	public func creerPont(_ p: PluginWindows) throws -> URL {
		let cible = paquet(p.nom)
		if fm.fileExists(atPath: cible.path) && reglages(p.nom) == nil {
			throw Erreur(
				"\(cible.lastPathComponent) existe déjà et n'a pas été créé par Bridge2Mac."
			)
		}
		let c = cible.appendingPathComponent("Contents")
		try? fm.removeItem(at: cible)
		for d in ["MacOS", "Resources"] {
			try fm.createDirectory(
				at: c.appendingPathComponent(d),
				withIntermediateDirectories: true
			)
		}
		let binaire = c.appendingPathComponent("MacOS/" + p.nom)
		try fm.copyItem(at: ressources.appendingPathComponent("bridge2mac-macos"), to: binaire)
		try fm.setAttributes([.posixPermissions: 0o755], ofItemAtPath: binaire.path)
		let conf = [
			"dll=" + p.dll.path, "helpers=" + dossierPont.path, "wine=" + wine.path,
			"prefix=" + prefixe.path,
		]
		try (conf.joined(separator: "\n") + "\n").write(
			to: c.appendingPathComponent("Resources/pont.conf"),
			atomically: true,
			encoding: .utf8
		)
		let ident = String(
			p.nom.unicodeScalars.map {
				$0.isASCII && (CharacterSet.alphanumerics.contains($0)) ? Character($0) : "-"
			}
		)
		let info: [String: Any] = [
			"CFBundleName": p.nom, "CFBundleExecutable": p.nom,
			"CFBundleIdentifier": "local.pontvst.plugin." + ident,
			"CFBundlePackageType": "BNDL", "CFBundleVersion": "1.0",
			"CFBundleShortVersionString": "1.0", "LSMinimumSystemVersion": "12.0",
		]
		try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0).write(
			to: c.appendingPathComponent("Info.plist")
		)
		let empreinte = try Self.empreinte(ressources.appendingPathComponent("bridge2mac-macos"))
		try empreinte.write(
			to: c.appendingPathComponent("Resources/bridge2mac.sha256"),
			atomically: true,
			encoding: .utf8
		)
		let r = try Self.lancer(
			URL(fileURLWithPath: "/usr/bin/codesign"),
			["--force", "--sign", "-", cible.path]
		)
		guard r.code == 0 else {
			throw Erreur("Signature de \(p.nom) impossible : \(r.sortie)")
		}
		return cible
	}

	// ca enleve juste le plugin de FL, le vrai plugin windows bouge pas
	public func retirerPont(_ p: PluginWindows) throws {
		guard reglages(p.nom) != nil else {
			return
		}
		try fm.removeItem(at: paquet(p.nom))
	}

	// FL ne scanne que le dossier CLAP systeme : on y deplace les anciens ponts
	func migrerPontsAnciens() {
		let systeme = URL(fileURLWithPath: "/Library/Audio/Plug-Ins/CLAP")
		guard dossierPlugins.standardizedFileURL.path == systeme.path else {
			return
		}
		let ancien = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(
			"Library/Audio/Plug-Ins/CLAP/PontVST"
		)
		guard fm.fileExists(atPath: ancien.path) else {
			return
		}
		let paquets =
			(try? fm.contentsOfDirectory(at: ancien, includingPropertiesForKeys: nil)) ?? []
		for bundle in paquets where bundle.pathExtension.lowercased() == "clap" {
			let cible = dossierPlugins.appendingPathComponent(bundle.lastPathComponent)
			if fm.fileExists(atPath: cible.path) {
				continue
			}
			do {
				try fm.moveItem(at: bundle, to: cible)
				journal("Pont \(bundle.lastPathComponent) déplacé dans \(dossierPlugins.path).")
			} catch {
				journal(
					"Déplacement de \(bundle.lastPathComponent) impossible : \(error.localizedDescription)"
				)
			}
		}
		let reste =
			((try? fm.contentsOfDirectory(at: ancien, includingPropertiesForKeys: nil)) ?? [])
			.filter { $0.lastPathComponent != ".DS_Store" }
		if reste.isEmpty {
			try? fm.removeItem(at: ancien)
		}
	}

	// les ponts deja crees gardent leur copie du binaire Mac : on la remplace
	// quand l'application fournit une version plus recente
	func rafraichirPonts() {
		let source = ressources.appendingPathComponent("bridge2mac-macos")
		guard let attendu = try? Self.empreinte(source) else {
			return
		}
		let paquets =
			(try? fm.contentsOfDirectory(
				at: dossierPlugins,
				includingPropertiesForKeys: nil
			)) ?? []
		for bundle in paquets where bundle.pathExtension.lowercased() == "clap" {
			let nom = bundle.deletingPathExtension().lastPathComponent
			let exe = bundle.appendingPathComponent("Contents/MacOS/" + nom)
			let marqueur = bundle.appendingPathComponent("Contents/Resources/bridge2mac.sha256")
			guard let conf = reglages(nom) else {
				continue
			}
			if let dll = conf["dll"], !fm.fileExists(atPath: dll) {
				try? fm.removeItem(at: bundle)
				journal("Pont \(nom) retiré (plugin introuvable).")
				continue
			}
			guard fm.fileExists(atPath: exe.path) else {
				continue
			}
			let actuel = (try? String(contentsOf: marqueur, encoding: .utf8))?
				.trimmingCharacters(in: .whitespacesAndNewlines)
			if actuel == attendu {
				continue
			}
			let ancienMarqueur = try? String(contentsOf: marqueur, encoding: .utf8)
			let tmp = exe.deletingLastPathComponent().appendingPathComponent(
				".bridge2mac-nouveau"
			)
			let backup = fm.temporaryDirectory.appendingPathComponent(
				"bridge2mac-" + UUID().uuidString
			)
			let old = backup.appendingPathComponent("ancien")
			do {
				try? fm.removeItem(at: tmp)
				try fm.createDirectory(at: backup, withIntermediateDirectories: true)
				try fm.copyItem(at: source, to: tmp)
				try fm.setAttributes(
					[.posixPermissions: 0o755], ofItemAtPath: tmp.path
				)
				try fm.moveItem(at: exe, to: old)
				try fm.moveItem(at: tmp, to: exe)
				try attendu.write(to: marqueur, atomically: true, encoding: .utf8)
				let r = try Self.lancer(
					URL(fileURLWithPath: "/usr/bin/codesign"),
					["--force", "--sign", "-", bundle.path]
				)
				if r.code == 0 {
					try? fm.removeItem(at: old)
					journal("Pont \(nom) mis à jour.")
				} else {
					try? fm.removeItem(at: exe)
					try fm.moveItem(at: old, to: exe)
					if let ancienMarqueur {
						try? ancienMarqueur.write(to: marqueur, atomically: true, encoding: .utf8)
					} else {
						try? fm.removeItem(at: marqueur)
					}
					journal(
						"Signature de \(nom) impossible : \(r.sortie.suffix(200))"
					)
				}
				try? fm.removeItem(at: backup)
			} catch {
				try? fm.removeItem(at: tmp)
				if fm.fileExists(atPath: old.path)
					&& !fm.fileExists(atPath: exe.path)
				{
					try? fm.moveItem(at: old, to: exe)
				}
				if let ancienMarqueur {
					try? ancienMarqueur.write(to: marqueur, atomically: true, encoding: .utf8)
				} else {
					try? fm.removeItem(at: marqueur)
				}
				journal(
					"Mise à jour de \(nom) impossible : \(error.localizedDescription)"
				)
				try? fm.removeItem(at: backup)
			}
		}
	}
}

extension Environnement {
	// pour voir si le plugin souvre sans lancer FL, bien pratique qd ca marche pas. ca cree aucun
	// CLAP
	public func tester(_ plugin: PluginWindows, controle: Bool = false) throws {
		guard pret, [32, 64].contains(plugin.bits),
			plugin.dll.resolvingSymlinksInPath().path.hasPrefix(
				disqueC.resolvingSymlinksInPath().path + "/"
			),
			let info = FichierWindows(url: plugin.dll), info.estVST2, info.bits == plugin.bits
		else {
			throw Erreur("VST2 indisponible. Relis la liste des plug-ins.")
		}
		try isoler()
		let nom = "preview\(plugin.bits).exe"
		let dossier = dossierPont.appendingPathComponent("tmp/" + UUID().uuidString)
		try fm.createDirectory(at: dossier, withIntermediateDirectories: true)
		defer { try? fm.removeItem(at: dossier) }
		let lecteur = dossier.appendingPathComponent(nom)
		try fm.copyItem(at: ressources.appendingPathComponent(nom), to: lecteur)
		journal("Test de \(plugin.nom) en cours. Ferme sa fenêtre pour terminer.")
		var args = [cheminWindows(lecteur), cheminWindows(plugin.dll)]
		if controle {
			args.append("--smoke")
		}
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

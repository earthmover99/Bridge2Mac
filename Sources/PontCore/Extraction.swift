import Foundation

extension Environnement {
	public func extraire(_ source: URL) throws {
		guard pret, source.pathExtension.lowercased() == "exe" else {
			throw Erreur("Choisis un fichier .exe après avoir créé l'environnement Windows.")
		}
		try isoler()
		let base = source.deletingPathExtension().lastPathComponent
		guard !["", ".", ".."].contains(base) else { throw Erreur("Nom de fichier invalide.") }
		var essais = [String]()
		for nom in ["innoextract", "7zz"] {
			guard let outil = trouverCommande(nom) else {
				essais.append("\(nom) absent")
				continue
			}
			let dossier = dossierPont.appendingPathComponent("tmp/" + UUID().uuidString)
			try fm.createDirectory(at: dossier, withIntermediateDirectories: true)
			defer { try? fm.removeItem(at: dossier) }
			journal("Extraction de \(source.lastPathComponent) avec \(nom)…")
			let args = nom == "innoextract"
				? ["-q", "-d", dossier.path, source.path]
				: ["x", "-y", "-bb0", "-bd", "-o" + dossier.path, "--", source.path]
			let r = try Self.lancer(outil, args, dossier: dossier)
			guard r.code == 0 else {
				essais.append("\(nom) (code \(r.code))")
				continue
			}
			let noms = try Self.nomsVST(dossier)
			guard !noms.isEmpty else {
				essais.append("\(nom) (aucun VST2)")
				continue
			}
			let parent = disqueC.appendingPathComponent("Program Files/VSTPlugins")
			try fm.createDirectory(at: parent, withIntermediateDirectories: true)
			let cible = destinationLibre(Self.nomDossierPropre(base, plugins: noms))
			try fm.moveItem(at: dossier, to: cible)
			journal("\(noms.count) VST2 détecté(s) dans \(source.lastPathComponent).")
			return
		}
		throw Erreur(
			"Extraction impossible. \(essais.joined(separator: ", ")). Utilise Ajouter pour exécuter l’installeur sous Wine ou relance la configuration des dépendances."
		)
	}

	static func compterVST(_ dossier: URL) throws -> Int {
		try nomsVST(dossier).count
	}

	static func nomsVST(_ dossier: URL) throws -> [String] {
		var erreur: Error?
		let cles: Set<URLResourceKey> = [.isSymbolicLinkKey, .isRegularFileKey, .isDirectoryKey]
		guard let fichiers = FileManager.default.enumerator(
			at: dossier, includingPropertiesForKeys: Array(cles),
			errorHandler: { _, e in
				erreur = e
				return false
			}
		) else {
			throw Erreur("Dossier extrait illisible.")
		}
		var noms: [String] = []
		for case let f as URL in fichiers {
			let v = try f.resourceValues(forKeys: cles)
			guard v.isSymbolicLink != true, v.isRegularFile == true || v.isDirectory == true
			else { throw Erreur("Lien ou fichier spécial dans l’archive. Import annulé.") }
			if v.isRegularFile == true, f.pathExtension.lowercased() == "dll",
				FichierWindows(url: f)?.estVST2 == true
			{
				noms.append(f.deletingPathExtension().lastPathComponent)
			}
		}
		if let erreur { throw erreur }
		return noms
	}
}

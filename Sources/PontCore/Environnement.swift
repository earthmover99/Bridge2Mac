import CryptoKit
import Foundation

public struct Erreur: LocalizedError {
	public let message: String
	public init(_ m: String) {
		message = m
	}
	public var errorDescription: String? { message }
}

// tout le coté windows : wine, le faux disque C et de quoi lancer des programmes dedans
public final class Environnement {
	// le wine pour mac fait par Gcenx (github.com/Gcenx/macOS_Wine_builds), on verifie le fichier
	// avant de linstaller
	public static let versionWine = "11.23"
	static let nomsAides = [
		"bridge2mac-host32.exe", "bridge2mac-host64.exe", "pont-natif.dylib",
		"SYNSOEMU.DLL",
	]
	static let adresseWine = URL(
		string:
			"https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.23/wine-devel-11.23-macos-x64.tar.xz"
	)!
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
		racine =
			env["PONT_DOSSIER"].map { URL(fileURLWithPath: $0) }
			?? maison.appendingPathComponent("Library/Application Support/PontVST")
		let systeme = URL(fileURLWithPath: "/Library/Audio/Plug-Ins/CLAP")
		if let chemin = env["PONT_CLAP"] {
			dossierPlugins = URL(fileURLWithPath: chemin)
		}
		else if FileManager.default.isWritableFile(atPath: systeme.path) {
			dossierPlugins = systeme
		}
		else {
			dossierPlugins = maison.appendingPathComponent(
				"Library/Audio/Plug-Ins/CLAP/PontVST"
			)
		}
		self.ressources = ressources
	}

	var dossierWine: URL { racine.appendingPathComponent("wine-" + Self.versionWine) }
	public var wine: URL {
		dossierWine.appendingPathComponent("Wine Devel.app/Contents/Resources/wine/bin/wine")
	}
	var wineserver: URL { wine.deletingLastPathComponent().appendingPathComponent("wineserver") }
	public var prefixe: URL { racine.appendingPathComponent("Windows") }
	public var disqueC: URL { prefixe.appendingPathComponent("drive_c") }
	var dossierPont: URL { disqueC.appendingPathComponent("pont") }
	var synsoemu: URL {
		disqueC.appendingPathComponent("windows/syswow64/SYNSOEMU.DLL")
	}
	var marqueurAides: URL { dossierPont.appendingPathComponent("aides.sha256") }
	public var sauvegardes: URL { racine.appendingPathComponent("Sauvegardes") }

	public var pret: Bool {
		fm.isExecutableFile(atPath: wine.path)
			&& fm.fileExists(atPath: prefixe.appendingPathComponent("system.reg").path)
			&& ["bridge2mac-host32.exe", "bridge2mac-host64.exe", "pont-natif.dylib"].allSatisfy {
				fm.fileExists(atPath: dossierPont.appendingPathComponent($0).path)
			}
			&& fm.fileExists(atPath: synsoemu.path)
	}

	// MARK: preparer

	// sans rosetta ya rien qui marche sur les mac M1 M2 M3 etc
	public static var rosettaManque: Bool {
		#if arch(arm64)
			return
				((try? lancer(URL(fileURLWithPath: "/usr/bin/arch"), ["-x86_64", "/usr/bin/true"])
				.code) ?? 1) != 0
		#else
			return false
		#endif
	}

	public func initialiserSiNecessaire() throws {
		migrerPontsAnciens()
		if pret {
			try synchroniserAides()
			rafraichirPonts()
			return
		}
		try fm.createDirectory(at: racine, withIntermediateDirectories: true)
		let verrou = open(racine.appendingPathComponent("initialisation.lock").path, O_CREAT | O_RDWR, 0o600)
		guard verrou >= 0 else { throw Erreur("Dossier de configuration inaccessible.") }
		defer { close(verrou) }
		guard flock(verrou, LOCK_EX) == 0 else { throw Erreur("Initialisation indisponible.") }
		if !pret { try preparer() }
		try synchroniserAides()
		rafraichirPonts()
	}

	public func preparer(progres: @escaping (Double) -> Void = { _ in }) throws {
		if Self.rosettaManque {
			throw Erreur(
				"Rosetta est nécessaire pour exécuter Wine sur ce Mac. Installe-le puis réessaie."
			)
		}
		try fm.createDirectory(at: racine, withIntermediateDirectories: true)
		if !fm.isExecutableFile(atPath: wine.path) {
			try installerWine(progres)
		}
		journal("Création de l'environnement Windows…")
		let r = try executerWine(["wineboot", "--update"])
		try attendreWine()
		guard r.code == 0, fm.fileExists(atPath: prefixe.appendingPathComponent("system.reg").path) else {
			throw Erreur(
				"Wine n'a pas créé l'environnement (code \(r.code)). \(r.sortie.suffix(400))"
			)
		}
		try isoler()
		try copierAides()
		journal("Environnement prêt.")
	}

	// ca telecharge wine tout seul, ya rien a faire a part attendre un peu
	private func installerWine(_ progres: @escaping (Double) -> Void) throws {
		let locale = ressources.appendingPathComponent("wine-" + Self.versionWine + ".tar.xz")
		let incluse = fm.fileExists(atPath: locale.path)
		let archive = incluse ? locale : racine.appendingPathComponent(UUID().uuidString + ".tar.xz")
		defer { if !incluse { try? fm.removeItem(at: archive) } }
		if !incluse {
			journal("Téléchargement de Wine \(Self.versionWine) (226 Mo)…")
			try Telechargement(progres).recuperer(Self.adresseWine, vers: archive)
		}
		journal("Vérification…")
		guard try Self.empreinte(archive) == Self.empreinteWine else {
			throw Erreur("Archive Wine incorrecte. Réinstalle Bridge2Mac.")
		}
		journal("Décompression de Wine…")
		let provisoire = racine.appendingPathComponent("wine-provisoire")
		try? fm.removeItem(at: provisoire)
		try fm.createDirectory(at: provisoire, withIntermediateDirectories: true)
		let r = try Self.lancer(
			URL(fileURLWithPath: "/usr/bin/tar"),
			["-xf", archive.path, "-C", provisoire.path]
		)
		guard r.code == 0 else {
			throw Erreur("Décompression de Wine impossible : \(r.sortie.suffix(300))")
		}
		try? fm.removeItem(at: dossierWine)
		try fm.moveItem(at: provisoire, to: dossierWine)
		guard fm.isExecutableFile(atPath: wine.path) else {
			throw Erreur("Wine est incomplet.")
		}
	}

	static func empreinte(_ f: URL) throws -> String {
		let h = try FileHandle(forReadingFrom: f)
		defer { try? h.close() }
		var s = SHA256()
		while let bloc = try h.read(upToCount: 4 << 20), !bloc.isEmpty {
			s.update(data: bloc)
		}
		return s.finalize().map { String(format: "%02x", $0) }.joined()
	}

	// comme ca un plugin windows va pas fouiller dans tes documents sans faire expres.
	// on enleve les raccourcis que wine met vers le mac : le disque Z (tout le mac), Documents,
	// Bureau etc.
	// attention ca protege pas dun vrai virus
	func isoler() throws {
		let lecteurs = prefixe.appendingPathComponent("dosdevices")
		for nom in (try? fm.contentsOfDirectory(atPath: lecteurs.path)) ?? []
		where nom.contains(":") && nom.lowercased() != "c:" {
			try fm.removeItem(at: lecteurs.appendingPathComponent(nom))
		}
		let utilisateurs = disqueC.appendingPathComponent("users")
		for u in (try? fm.contentsOfDirectory(atPath: utilisateurs.path)) ?? [] {
			let dossier = utilisateurs.appendingPathComponent(u)
			for nom in (try? fm.contentsOfDirectory(atPath: dossier.path)) ?? [] {
				let f = dossier.appendingPathComponent(nom)
				guard (try? fm.destinationOfSymbolicLink(atPath: f.path)) != nil else {
					continue
				}
				try fm.removeItem(at: f)  // juste le lien, jamais le vrai dossier du mac
				try fm.createDirectory(at: f, withIntermediateDirectories: true)
			}
		}
	}

	func copierAides() throws {
		try fm.createDirectory(
			at: dossierPont.appendingPathComponent("tmp"),
			withIntermediateDirectories: true
		)
		for nom in ["bridge2mac-host32.exe", "bridge2mac-host64.exe", "pont-natif.dylib"] {
			let cible = dossierPont.appendingPathComponent(nom)
			try? fm.removeItem(at: cible)
			try fm.copyItem(at: ressources.appendingPathComponent(nom), to: cible)
		}
		try fm.createDirectory(
			at: synsoemu.deletingLastPathComponent(),
			withIntermediateDirectories: true
		)
		try? fm.removeItem(at: synsoemu)
		try fm.copyItem(
			at: ressources.appendingPathComponent("SYNSOEMU.DLL"),
			to: synsoemu
		)
		if let empreinte = empreinteAides {
			try empreinte.write(to: marqueurAides, atomically: true, encoding: .utf8)
		}
	}

	var empreinteAides: String? {
		var h = SHA256()
		for nom in Self.nomsAides {
			guard let e = try? Self.empreinte(ressources.appendingPathComponent(nom))
			else {
				return nil
			}
			h.update(data: Data(e.utf8))
			h.update(data: Data([0]))
		}
		return h.finalize().map { String(format: "%02x", $0) }.joined()
	}

	func synchroniserAides() throws {
		guard let attendu = empreinteAides else { return }
		let actuel = (try? String(contentsOf: marqueurAides, encoding: .utf8))?
			.trimmingCharacters(in: .whitespacesAndNewlines)
		guard actuel != attendu else { return }
		try copierAides()
	}

	// MARK: lancer des programmes

	@discardableResult
	public func executerWine(_ arguments: [String], dossier: URL? = nil) throws -> (
		code: Int32, sortie: String
	) {
		try Self.lancer(wine, arguments, dossier: dossier, environnement: variables)
	}

	// met les trucs windows que certains plugins demandent (visual c++, polices). faut avoir
	// winetricks avec homebrew
	public func installerComposantsCompatibilite() throws {
		guard pret else {
			throw Erreur("Crée d'abord l'environnement Windows.")
		}

		guard let winetricks = trouverCommande("winetricks") else {
			throw Erreur(
				"Winetricks n'est pas installé. Ouvre Terminal et exécute : brew install winetricks"
			)
		}
		guard trouverCommande("cabextract") != nil else {
			throw Erreur(
				"Il manque cabextract. Ouvre Terminal et exécute : brew install cabextract"
			)
		}

		let maj = try executerWine(["wineboot", "--update"])
		guard maj.code == 0 else {
			throw Erreur(
				"La mise à jour de l'environnement Windows a échoué (code \(maj.code)). \(maj.sortie.suffix(400))"
			)
		}
		try attendreWine()
		journal(
			"Installation des composants Windows : Visual C++ 6, Visual C++ 2015–2022, polices et Wine Mono…"
		)

		var e = variables
		let chemins = [
			ressources.appendingPathComponent("outils").path,
			wine.deletingLastPathComponent().path,
			"/opt/homebrew/bin", "/usr/local/bin",
			"/opt/homebrew/sbin", "/usr/local/sbin",
			"/usr/bin", "/bin",
		]
		e["PATH"] = (chemins + (e["PATH"] ?? "").split(separator: ":").map(String.init))
			.filter { !$0.isEmpty }.joined(separator: ":")
		// on force winetricks a prendre notre wine a nous, pas un autre qui traine sur le mac
		e["WINE"] = wine.path
		e["WINESERVER"] = wineserver.path
		e["WINEPREFIX"] = prefixe.path

		let r = try Self.lancer(
			URL(fileURLWithPath: "/bin/bash"),
			[winetricks.path, "-q", "vcrun6sp6", "vcrun2022", "corefonts"],
			environnement: e
		)
		guard r.code == 0 else {
			let detail = r.sortie.trimmingCharacters(in: .whitespacesAndNewlines).suffix(700)
			throw Erreur("L'installation des composants a échoué (code \(r.code)). \(detail)")
		}
		journal("Composants Windows installés.")
	}

	func trouverCommande(_ nom: String) -> URL? {
		let inclus = ressources.appendingPathComponent("outils/" + nom)
		if fm.isExecutableFile(atPath: inclus.path) { return inclus }
		let systemPath = ProcessInfo.processInfo.environment["PATH"] ?? ""
		let dossiers =
			[
				"/opt/homebrew/bin", "/usr/local/bin", "/opt/homebrew/sbin",
				"/usr/local/sbin", "/usr/bin", "/bin",
			] + systemPath.split(separator: ":").map(String.init)
		for dossier in dossiers {
			let candidat = URL(fileURLWithPath: dossier, isDirectory: true).appendingPathComponent(
				nom
			)
			if fm.isExecutableFile(atPath: candidat.path) {
				return candidat
			}
		}
		return nil
	}

	private var variables: [String: String] {
		var e = ProcessInfo.processInfo.environment
		e["WINEPREFIX"] = prefixe.path
		e["WINEDEBUG"] = e["WINEDEBUG"] ?? "-all"
		// pas de raccourcis windows partout sur le mac
		e["WINEDLLOVERRIDES"] = "winemenubuilder.exe=d"
		return e
	}

	func attendreWine() throws {
		_ = try Self.lancer(wineserver, ["-w"], environnement: variables)
	}
	public func arreterWine() throws {
		_ = try Self.lancer(wineserver, ["-k"], environnement: variables)
	}

	static func lancer(
		_ programme: URL,
		_ arguments: [String],
		dossier: URL? = nil,
		environnement: [String: String]? = nil
	) throws -> (code: Int32, sortie: String) {
		// on ecrit la sortie dans un fichier, sinon un programme qui reste ouvert derriere bloque
		// lappli
		let f = FileManager.default.temporaryDirectory.appendingPathComponent(
			"pont-" + UUID().uuidString
		)
		FileManager.default.createFile(atPath: f.path, contents: nil)
		defer { try? FileManager.default.removeItem(at: f) }
		let h = try FileHandle(forWritingTo: f)
		defer { try? h.close() }
		let p = Process()
		p.executableURL = programme
		p.arguments = arguments
		if let d = dossier {
			p.currentDirectoryURL = d
		}
		if let e = environnement {
			p.environment = e
		}
		p.standardInput = FileHandle.nullDevice
		p.standardOutput = h
		p.standardError = h
		try p.run()
		p.waitUntilExit()
		return (
			p.terminationStatus, (try? String(decoding: Data(contentsOf: f), as: UTF8.self)) ?? ""
		)
	}

	// c ici que ca trie : installeur, plugin tout seul ou dossier entier
	public func ajouter(_ source: URL) throws {
		guard pret else {
			throw Erreur("L'environnement Windows n'est pas encore prêt.")
		}
		try isoler()
		var estDossier: ObjCBool = false
		guard fm.fileExists(atPath: source.path, isDirectory: &estDossier) else {
			throw Erreur("Fichier introuvable : \(source.lastPathComponent)")
		}
		if (estDossier.boolValue || source.pathExtension.lowercased() == "iso")
			&& Self.contientISO(source)
		{
			throw Erreur(
				"Image ISO détectée. Ouvre-la dans le Finder et sélectionne directement le fichier .exe ou .msi du disque."
			)
		}
		if estDossier.boolValue {
			try ajouterDossier(source)
			return
		}
		switch source.pathExtension.lowercased() {
			case "exe", "msi": try installer(source)
			case "dll":
				guard let info = FichierWindows(url: source), info.estVST2 else {
					throw Erreur(
						"\(source.lastPathComponent) n'est pas un plugin VST2. S'il va avec un plugin, glisse le dossier entier."
					)
				}
				let dossier = try nouveauDossier(source.deletingPathExtension().lastPathComponent)
				try fm.copyItem(
					at: source,
					to: dossier.appendingPathComponent(source.lastPathComponent)
				)
				journal("\(source.lastPathComponent) copié.")
			case "vst3":
				throw Erreur(
					"Les plugins VST3 ne sont pas encore gérés. Prends la version VST2 (.dll) si elle existe."
				)
			default:
				throw Erreur(
					"\(source.lastPathComponent) : glisse un .exe, un .msi, un .dll ou un dossier."
				)
		}
	}

	// si le nom est deja pris ca met un 2, on ecrase jamais rien
	func destinationLibre(_ nom: String) -> URL {
		let base = disqueC.appendingPathComponent("Program Files/VSTPlugins")
		var d = base.appendingPathComponent(nom)
		var n = 2
		while fm.fileExists(atPath: d.path) {
			d = base.appendingPathComponent("\(nom) \(n)")
			n += 1
		}
		return d
	}

	private func nouveauDossier(_ nom: String) throws -> URL {
		let d = destinationLibre(nom)
		try fm.createDirectory(at: d, withIntermediateDirectories: true)
		return d
	}

	static func nomDossierPropre(_ brut: String, plugins: [String] = []) -> String {
		let suffixes = [
			"setup", "installer", "installation", "install", "x86", "x64",
			"win32", "win64", "32bit", "64bit", "32 bits", "64 bits", "vst2", "vst",
		]
		func nettoie(_ s: String) -> String {
			s.trimmingCharacters(in: CharacterSet(charactersIn: " _-."))
		}
		var nom = brut.trimmingCharacters(in: .whitespacesAndNewlines)
		while nom.hasSuffix(")"), let ouv = nom.lastIndex(of: "(") {
			let dedans = nom[nom.index(after: ouv)..<nom.index(before: nom.endIndex)].lowercased()
			guard suffixes.contains(dedans) else { break }
			nom = nettoie(String(nom[..<ouv]))
		}
		var change = true
		while change {
			change = false
			let bas = nom.lowercased()
			for mot in suffixes where bas.hasSuffix(mot) {
				let coupe = nom.index(nom.endIndex, offsetBy: -mot.count)
				let avant = nom[..<coupe]
				let dernier = avant.last
				if dernier == nil || dernier!.isWhitespace || dernier == "_"
					|| dernier == "-" || dernier == "."
				{
					nom = nettoie(String(avant))
					change = true
					break
				}
			}
		}
		if nom.isEmpty || suffixes.contains(nom.lowercased()) {
			let noms = plugins.filter { !$0.isEmpty }.sorted {
				$0.localizedCaseInsensitiveCompare($1) == .orderedAscending
			}
			if let premier = noms.first {
				nom = premier
			}
		}
		return nom.isEmpty ? "Plugin" : nom
	}

	public static func contientISO(_ source: URL) -> Bool {
		if source.pathExtension.lowercased() == "iso" {
			return true
		}
		let voisins =
			(try? FileManager.default.contentsOfDirectory(
				at: source,
				includingPropertiesForKeys: nil
			)) ?? []
		return voisins.contains { $0.pathExtension.lowercased() == "iso" }
	}

	private func ajouterDossier(_ source: URL) throws {
		let fichiers =
			(fm.enumerator(at: source, includingPropertiesForKeys: nil)?.allObjects as? [URL]) ?? []
		let vst = fichiers.filter {
			$0.pathExtension.lowercased() == "dll" && FichierWindows(url: $0)?.estVST2 == true
		}.map { $0.deletingPathExtension().lastPathComponent }
		if !vst.isEmpty {
			let nom = Self.nomDossierPropre(source.lastPathComponent, plugins: vst)
			let d = try nouveauDossier(nom)
			try fm.removeItem(at: d)
			try fm.copyItem(at: source, to: d)
			journal("Dossier \(source.lastPathComponent) copié sous \(nom).")
			return
		}
		let programmes = fichiers.filter { ["exe", "msi"].contains($0.pathExtension.lowercased()) }
		let installeurs = programmes.filter {
			let n = $0.lastPathComponent.lowercased()
			if n.hasPrefix("unins") || n.contains("uninstall") { return false }
			return n.contains("setup") || n.contains("install")
		}
		guard
			let choix = programmes.count == 1
				? programmes[0] : (installeurs.count == 1 ? installeurs[0] : nil)
		else {
			throw Erreur(
				programmes.isEmpty
					? "Aucun plugin VST2 ni installeur dans ce dossier."
					: "Plusieurs programmes dans ce dossier : glisse directement le bon."
			)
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
			let relatif = source.standardizedFileURL.path.dropFirst(
				d.standardizedFileURL.path.count + 1
			)
			programme = copie.appendingPathComponent(String(relatif))
		} else {
			try fm.copyItem(at: source, to: programme)
			// les gros installeurs ont leurs fichiers a coté : Setup.exe, Setup-1.bin,
			// Setup-2.bin...
			let debut = source.deletingPathExtension().lastPathComponent.lowercased()
			let voisins =
				(try? fm.contentsOfDirectory(
					at: source.deletingLastPathComponent(),
					includingPropertiesForKeys: nil
				)) ?? []
			for v in voisins where Self.annexe(v, debut: debut) {
				guard (try v.resourceValues(forKeys: [.isSymbolicLinkKey])).isSymbolicLink != true
				else {
					continue
				}
				try fm.copyItem(at: v, to: depot.appendingPathComponent(v.lastPathComponent))
			}
		}
		journal("\(source.lastPathComponent) est ouvert : termine l'installation dans sa fenêtre.")
		let cible = cheminWindows(programme)
		let arguments =
			programme.pathExtension.lowercased() == "msi" ? ["msiexec", "/i", cible] : [cible]
		var env = variables
		env["WINEDEBUG"] = "-all,err+all"
		let r = try Self.lancer(
			wine,
			arguments,
			dossier: programme.deletingLastPathComponent(),
			environnement: env
		)
		if r.code != 0 {
			let lignes = r.sortie.split(separator: "\n").filter { !$0.contains("winemenubuilder") }
			let detail = lignes.suffix(3).map { String($0.prefix(240)) }.joined(separator: "\n")
			throw Erreur(
				"\(source.lastPathComponent) s’est arrêté avec le code \(r.code).\n\(detail)"
			)
		}
		journal("\(source.lastPathComponent) terminé.")
	}

	// dit si un fichier va avec linstalleur, sans eux ca plante
	static func annexe(_ fichier: URL, debut: String) -> Bool {
		let nom = fichier.lastPathComponent.lowercased()
		if nom == "installer data" {
			return true
		}
		if nom == debut + ".exe.config" {
			return true
		}
		return ["bin", "cab"].contains(fichier.pathExtension.lowercased())
			&& (nom.hasPrefix(debut) || nom == "data1.cab")
	}

	func cheminWindows(_ f: URL) -> String {
		"C:" + f.path.dropFirst(disqueC.path.count).replacingOccurrences(of: "/", with: "\\")
	}

	// MARK: les programmes installés (le menu demarrer)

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
			let fichiers =
				(fm.enumerator(at: m, includingPropertiesForKeys: nil)?.allObjects as? [URL]) ?? []
			r += fichiers.filter { $0.pathExtension.lowercased() == "lnk" }.map {
				Programme(url: $0)
			}
		}
		return r.sorted { $0.nom.localizedCaseInsensitiveCompare($1.nom) == .orderedAscending }
	}

	public func ouvrir(_ p: Programme) throws {
		try isoler()
		let r = try executerWine(["start", "/wait", cheminWindows(p.url)])
		if r.code != 0 {
			journal("\(p.nom) s'est arrêté avec le code \(r.code).")
		}
	}

	// MARK: les sauvegardes

	// fais une sauvegarde avant de tester des trucs chelous stp
	public func sauvegarder() throws -> URL {
		try arreterWine()
		try fm.createDirectory(at: sauvegardes, withIntermediateDirectories: true)
		let f = DateFormatter()
		f.locale = Locale(identifier: "en_US_POSIX")
		f.dateFormat = "yyyy-MM-dd HH-mm-ss"
		let cible = sauvegardes.appendingPathComponent(f.string(from: Date()))
		// direct et ca prend pas 2 fois la place (disque APFS)
		try fm.copyItem(at: prefixe, to: cible)
		return cible
	}

	public func listeSauvegardes() -> [URL] {
		((try? fm.contentsOfDirectory(
			at: sauvegardes,
			includingPropertiesForKeys: nil,
			options: .skipsHiddenFiles
		)) ?? [])
		.sorted { $0.lastPathComponent > $1.lastPathComponent }
	}

	// remet une sauvegarde, ce que tavais avant va a la corbeille
	public func restaurer(_ s: URL) throws {
		try arreterWine()
		let copie = racine.appendingPathComponent("Windows-restauration")
		try? fm.removeItem(at: copie)
		try fm.copyItem(at: s, to: copie)
		if fm.fileExists(atPath: prefixe.path) {
			try fm.trashItem(at: prefixe, resultingItemURL: nil)
		}
		try fm.moveItem(at: copie, to: prefixe)
		try copierAides()
		rafraichirPonts()
	}

	// on repart de zero, lancien va a la corbeille donc c rattrapable
	public func remettreAZero() throws {
		try arreterWine()
		if fm.fileExists(atPath: prefixe.path) {
			try fm.trashItem(at: prefixe, resultingItemURL: nil)
		}
		try preparer()
		rafraichirPonts()
	}
}

// telecharge un fichier et dit ou ca en est
final class Telechargement: NSObject, URLSessionDownloadDelegate {
	private let progres: (Double) -> Void
	private let fini = DispatchSemaphore(value: 0)
	private var cible: URL?
	private var erreur: Error?

	init(_ p: @escaping (Double) -> Void) {
		progres = p
	}

	func recuperer(_ u: URL, vers f: URL) throws {
		cible = f
		let s = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)
		s.downloadTask(with: u).resume()
		fini.wait()
		s.finishTasksAndInvalidate()
		if let e = erreur {
			throw e
		}
	}

	func urlSession(
		_ s: URLSession,
		downloadTask t: URLSessionDownloadTask,
		didWriteData: Int64,
		totalBytesWritten n: Int64,
		totalBytesExpectedToWrite total: Int64
	) {
		if total > 0 {
			progres(Double(n) / Double(total))
		}
	}

	func urlSession(
		_ s: URLSession,
		downloadTask t: URLSessionDownloadTask,
		didFinishDownloadingTo f: URL
	) {
		let code = (t.response as? HTTPURLResponse)?.statusCode ?? 0
		guard code == 200, let c = cible else {
			erreur = Erreur("Téléchargement refusé (code \(code)).")
			return
		}
		do {
			try FileManager.default.moveItem(at: f, to: c)
		} catch {
			erreur = error
		}
	}

	func urlSession(_ s: URLSession, task: URLSessionTask, didCompleteWithError e: Error?) {
		if let e = e {
			erreur = e
		}
		fini.signal()
	}
}

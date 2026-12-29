import Foundation
import Testing
@testable import PontCore

struct PontCoreTests {
	@Test func testNomsUniques() {
		let l = [
			("/c/a/Synth.dll", 32), ("/c/b/synth.dll", 64), ("/c/d/synth.dll", 64),
			("/c/e/Autre.dll", 64),
		].map { (URL(fileURLWithPath: $0.0), $0.1) }
		#expect(
			Environnement.nommer(l).map(\.2) == [
				"Synth (32 bits)", "synth (64 bits)", "synth (64 bits) 2", "Autre",
			]
		)
	}

	@Test func testFichiersInvalides() {
		#expect(FichierWindows(donnees: Data()) == nil)
		#expect(FichierWindows(donnees: Data("MZ".utf8)) == nil)
		#expect(FichierWindows(donnees: Data(repeating: 0xFF, count: 5000)) == nil)
	}

	@Test func testIsolerNeToucheQueLesLiens() throws {
		let fm = FileManager.default
		let t = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString)
		defer { try? fm.removeItem(at: t) }
		setenv("PONT_DOSSIER", t.path, 1)
		defer { unsetenv("PONT_DOSSIER") }
		let e = Environnement(ressources: t)
		let mac = t.appendingPathComponent("DocumentsDuMac")
		try fm.createDirectory(at: mac, withIntermediateDirectories: true)
		try Data("x".utf8).write(to: mac.appendingPathComponent("precieux.txt"))
		let moi = e.disqueC.appendingPathComponent("users/moi")
		let lecteurs = e.prefixe.appendingPathComponent("dosdevices")
		for d in [moi, lecteurs] {
			try fm.createDirectory(at: d, withIntermediateDirectories: true)
		}
		try fm.createSymbolicLink(
			at: moi.appendingPathComponent("Documents"),
			withDestinationURL: mac
		)
		try fm.createSymbolicLink(
			atPath: lecteurs.appendingPathComponent("c:").path,
			withDestinationPath: "../drive_c"
		)
		try fm.createSymbolicLink(
			atPath: lecteurs.appendingPathComponent("z:").path,
			withDestinationPath: "/"
		)
		try e.isoler()
		#expect(fm.fileExists(atPath: mac.appendingPathComponent("precieux.txt").path))
		#expect(!fm.fileExists(atPath: moi.appendingPathComponent("Documents/precieux.txt").path))
		#expect(try fm.contentsOfDirectory(atPath: lecteurs.path) == ["c:"])
	}
}

extension PontCoreTests {
	@Test func annexesEtChemins() {
		let e = Environnement(ressources: URL(fileURLWithPath: "/tmp"))
		let f = e.disqueC.appendingPathComponent("Dossier été/Mon Setup.EXE")
		#expect(e.cheminWindows(f) == "C:\\Dossier été\\Mon Setup.EXE")
		for nom in ["Setup-1.BIN", "Installer Data", "setup.exe.config", "setup-2.cab"] {
			#expect(Environnement.annexe(URL(fileURLWithPath: nom), debut: "setup"))
		}
		#expect(!Environnement.annexe(URL(fileURLWithPath: "autre.exe"), debut: "setup"))
	}
}

extension PontCoreTests {
	@Test func choixImageDisque() throws {
		let fm = FileManager.default
		let d = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString)
		try fm.createDirectory(at: d, withIntermediateDirectories: true)
		defer { try? fm.removeItem(at: d) }
		let exe = d.appendingPathComponent("Autre Setup.exe")
		try Data().write(to: exe)
		#expect(!Environnement.contientISO(d))
		let iso = d.appendingPathComponent("Programme.ISO")
		try Data().write(to: iso)
		#expect(Environnement.contientISO(d))
		#expect(Environnement.contientISO(iso))
		#expect(!Environnement.contientISO(exe))
	}
}

extension PontCoreTests {
	@Test func conservePontExistant() {
		let x86 = URL(fileURLWithPath: "/32/Synth.dll")
		let x64 = URL(fileURLWithPath: "/64/Synth.dll")
		let noms = Environnement.nommer([(x86, 32), (x64, 64)], existants: [x64.path: "Synth"])
		#expect(noms.map(\.2) == ["Synth (32 bits)", "Synth"])
	}

	@Test func nomsDeDossiersDePlugins() {
		#expect(Environnement.nomDossierPropre("Nexus 2 Setup") == "Nexus 2")
		#expect(Environnement.nomDossierPropre("Nexus 2 (x64)") == "Nexus 2")
		#expect(Environnement.nomDossierPropre("Purity_x64") == "Purity")
		#expect(Environnement.nomDossierPropre("Setup", plugins: ["Nexus"]) == "Nexus")
		#expect(Environnement.nomDossierPropre("Nexus") == "Nexus")
	}

	@Test func nomsDePontsReserventLesClapExistants() {
		let noms = Environnement.nommer(
			[(URL(fileURLWithPath: "/c/Nexus.dll"), 64)],
			reserves: ["nexus"]
		)
		#expect(noms.map(\.2) == ["Nexus (64 bits)"])
	}

	@Test func extractionRefuseLiensEtIgnoreFaussesDLL() throws {
		let fm = FileManager.default
		let d = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString)
		try fm.createDirectory(at: d, withIntermediateDirectories: true)
		defer { try? fm.removeItem(at: d) }
		try Data("MZ".utf8).write(to: d.appendingPathComponent("Instrument.dll"))
		#expect(try Environnement.compterVST(d) == 0)
		try fm.createSymbolicLink(at: d.appendingPathComponent("lien"), withDestinationURL: d)
		#expect(throws: Erreur.self) { try Environnement.compterVST(d) }
	}
}

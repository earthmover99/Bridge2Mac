// la meme chose que lappli mais dans le terminal, c pour tester et depanner
import Foundation
import PontCore

let a = CommandLine.arguments
let ressources =
	ProcessInfo.processInfo.environment["PONT_RESSOURCES"].map { URL(fileURLWithPath: $0) }
	?? Bundle.main.resourceURL!
let env = Environnement(ressources: ressources)
env.journal = { print($0) }
do {
	switch a.count > 1 ? a[1] : "" {
		case "initialiser": try env.initialiserSiNecessaire()
		case "preparer": try env.preparer()
		case "configurer":
			try env.initialiserSiNecessaire()
			try env.installerComposantsCompatibilite()
		case "extraire" where a.count == 3:
			try env.extraire(URL(fileURLWithPath: a[2]))
		case "ajouter" where a.count > 2: try env.ajouter(URL(fileURLWithPath: a[2]))
		case "controle-vst" where a.count == 3:
			guard let p = env.plugins().first(where: { $0.nom == a[2] }) else {
				throw Erreur("VST introuvable.")
			}
			try env.tester(p, controle: true)
		case "liste":
			for p in env.plugins() {
				print("\(p.nom) | \(p.bits) bits | \(p.pontCree ? "pont créé" : "sans pont")")
			}
			for p in env.programmes() {
				print("programme : \(p.nom)")
			}
		case "ponts": for p in env.plugins() { print(try env.creerPont(p).path) }
		case "sauvegarder": print(try env.sauvegarder().path)
		default:
			print("pontcli initialiser | preparer | configurer | extraire <exe> | ajouter <fichier> | liste | ponts | sauvegarder")
			exit(2)
	}
} catch {
	print("ERREUR : \(error.localizedDescription)")
	exit(1)
}

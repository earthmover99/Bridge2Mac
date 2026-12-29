import AppKit
import PontCore
import SwiftUI
import UniformTypeIdentifiers

// le cerveau de la fenetre, tout ce qui saffiche vient dici
final class Modele: ObservableObject {
    let env = Environnement(ressources: Bundle.main.resourceURL ?? Bundle.main.bundleURL)
    @Published var plugins: [PluginWindows] = []
    @Published var programmes: [Environnement.Programme] = []
    @Published var sauvegardes: [URL] = []
    @Published var message = ""
    @Published var erreur: String?
    @Published var occupe = false
    @Published var progres: Double?
    @Published var pret = false
    private let file = DispatchQueue(label: "pontvst.travail")

    init() {
        env.journal = { m in DispatchQueue.main.async { self.message = m; self.progres = nil } }
        relire()
    }

    // un seul truc a la fois sinon c le bordel, et la fenetre freeze pas pendant ce temps
    func faire(_ travail: @escaping (Environnement) throws -> Void) {
        guard !occupe else { return }
        occupe = true
        erreur = nil
        file.async {
            var souci: String?
            do { try travail(self.env) } catch { souci = error.localizedDescription }
            self.lire { self.erreur = souci; self.occupe = false; self.progres = nil }
        }
    }

    func relire() { file.async { self.lire {} } }

    private func lire(_ ensuite: @escaping () -> Void) {
        let pret = env.pret
        let pl = pret ? env.plugins() : [], pr = pret ? env.programmes() : [], s = env.listeSauvegardes()
        DispatchQueue.main.async {
            self.pret = pret; self.plugins = pl; self.programmes = pr; self.sauvegardes = s
            ensuite()
        }
    }

    func preparer() {
        faire { e in try e.preparer { v in DispatchQueue.main.async { self.progres = v } } }
    }

    // tu glisses ton plugin et c bon il est direct dispo dans FL
    func ajouter(_ fichiers: [URL]) {
        var selection: [URL] = []
        for f in fichiers {
            if Environnement.contientISO(f) {
                let panneau = NSOpenPanel()
                panneau.title = "Choisir le programme du disque"
                panneau.message = "Ouvre l’image ISO dans le Finder, puis choisis le fichier .exe ou .msi sur le disque monté. Aucun programme du dossier ne sera lancé automatiquement."
                panneau.directoryURL = URL(fileURLWithPath: "/Volumes", isDirectory: true)
                panneau.allowedContentTypes = ["exe", "msi"].compactMap { UTType(filenameExtension: $0) }
                panneau.prompt = "Choisir"
                guard panneau.runModal() == .OK, let cible = panneau.url else { return }
                selection.append(cible)
            } else { selection.append(f) }
        }
        let choix = selection
        faire { e in
            let avant = Set(e.plugins().map(\.dll))
            for f in choix { try e.ajouter(f) }
            for p in e.plugins() where !avant.contains(p.dll) { try e.creerPont(p) }   // les nouveaux sont prêts tout de suite
        }
    }

    // Ouvrir un programme n'occupe pas l'appli : il peut rester ouvert longtemps.
    func ouvrir(_ p: Environnement.Programme) {
        DispatchQueue.global().async {
            do { try self.env.ouvrir(p) } catch { DispatchQueue.main.async { self.erreur = error.localizedDescription } }
            self.relire()
        }
    }
}

@main
struct PontVSTApp: App {
    @StateObject private var modele = Modele()
    var body: some Scene {
        WindowGroup("Bridge2Mac") { Fenetre().environmentObject(modele).frame(minWidth: 520, minHeight: 400) }
            .commands { CommandGroup(replacing: .newItem) {} }
    }
}

/// L'état de la fenêtre. Pas de @State : dans les SDK récents c'est une macro, absente sans Xcode complet.
final class EtatFenetre: ObservableObject {
    @Published var survol = false
    @Published var aRestaurer: URL?
    @Published var confirmeZero = false
}

/// Le logo, noir ou blanc selon l'apparence du Mac.
struct Logo: View {
    private var image: NSImage? {
        let i = NSImage(named: "logo-petit")
        i?.isTemplate = true
        return i
    }
    var body: some View {
        if let i = image {
            Image(nsImage: i).resizable().interpolation(.high).antialiased(true).scaledToFit().frame(width: 72).foregroundColor(.primary).accessibilityLabel("ATM")
        }
    }
}

struct Fenetre: View {
    @EnvironmentObject var m: Modele
    @StateObject private var vue = EtatFenetre()

    var body: some View {
        VStack(spacing: 0) {
            if m.pret { listes } else { accueil }
            Divider()
            pied
        }
        .background(vue.survol ? Color.accentColor.opacity(0.12) : Color.clear)
        .onDrop(of: [.fileURL], isTargeted: $vue.survol) { deposer($0) }
        .toolbar {
            if m.pret {
                Button("Ajouter…") { choisir() }.disabled(m.occupe)
                Menu("Environnement") {
                    Button("Sauvegarder") { m.faire { _ = try $0.sauvegarder(); $0.journal("Sauvegarde faite.") } }
                    Menu("Revenir à une sauvegarde") {
                        ForEach(m.sauvegardes, id: \.self) { s in Button(s.lastPathComponent) { vue.aRestaurer = s } }
                    }.disabled(m.sauvegardes.isEmpty)
                    Button("Voir le disque C:") { NSWorkspace.shared.open(m.env.disqueC) }
                    Button("Installer les composants Windows") {
                        m.faire { try $0.installerComposantsCompatibilite() }
                    }
                    Button("Relire la liste") { m.relire() }
                    Divider()
                    Button("Remettre à zéro…") { vue.confirmeZero = true }
                }.disabled(m.occupe)
            }
        }
        .alert("Remettre l'environnement Windows à zéro ?", isPresented: $vue.confirmeZero) {
            Button("Remettre à zéro", role: .destructive) { m.faire { try $0.remettreAZero() } }
            Button("Annuler", role: .cancel) {}
        } message: { Text("Les plugins et programmes Windows installés vont à la Corbeille. Ferme d'abord ton logiciel de musique.") }
        .alert("Revenir à cette sauvegarde ?", isPresented: Binding(get: { vue.aRestaurer != nil }, set: { if !$0 { vue.aRestaurer = nil } })) {
            Button("Revenir") { if let s = vue.aRestaurer { m.faire { try $0.restaurer(s) } } }
            Button("Annuler", role: .cancel) {}
        } message: { Text("L'environnement actuel va à la Corbeille. Ferme d'abord ton logiciel de musique.") }
    }

    // la premiere page, qd ya encore rien dinstallé
    private var accueil: some View {
        VStack(spacing: 20) {
            Text("Bridge2Mac").font(.largeTitle.weight(.semibold))
            Text("Utilise tes plugins Windows sur Mac.")
            Button("Créer l'environnement") { m.preparer() }.keyboardShortcut(.defaultAction).disabled(m.occupe)
            Text("Télécharge 226 Mo, occupe environ 1 Go.").font(.caption).foregroundColor(.secondary)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private var listes: some View {
        VStack(spacing: 0) {
            if m.plugins.isEmpty && m.programmes.isEmpty {
                Text("Glisse ici un plugin ou un installeur Windows.").foregroundColor(.secondary)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                List {
                    if !m.plugins.isEmpty { Section("Plugins") { ForEach(m.plugins) { ligne($0) } } }
                    if !m.programmes.isEmpty {
                        Section("Programmes") {
                            ForEach(m.programmes) { p in
                                HStack { Text(p.nom); Spacer(); Button("Ouvrir") { m.ouvrir(p) } }.padding(.vertical, 4)
                            }
                        }
                    }
                }
            }
        }
    }

    // une ligne = un plugin. le bouton a droite lenleve de FL mais le desinstalle pas tkt
    private func ligne(_ p: PluginWindows) -> some View {
        HStack(spacing: 12) {
            Text(p.nom)
            Text("\(p.bits) bits").font(.caption).foregroundColor(.secondary)
            Spacer()
            Button("Tester") { m.faire { try $0.tester(p) } }
                .help("Ouvrir \(p.nom) sans passer par le logiciel de musique")
            Toggle("Actif sur Mac", isOn: Binding(get: { p.pontCree }, set: { v in
                m.faire { if v { try $0.creerPont(p) } else { try $0.retirerPont(p) } }
            }))
            .toggleStyle(.switch).labelsHidden()
            .help("Proposer \(p.nom) dans le logiciel de musique")
        }
        .disabled(m.occupe).padding(.vertical, 4)
    }

    // en bas : ce que lappli est en train de faire, mon insta et le logo ATM
    private var pied: some View {
        HStack(spacing: 12) {
            if let v = m.progres { ProgressView(value: v).frame(width: 140) } else if m.occupe { ProgressView().controlSize(.small) }
            if let e = m.erreur { Text(e).foregroundColor(.red).textSelection(.enabled) } else { Text(m.message).foregroundColor(.secondary) }
            Spacer()
            Link("@deuxmilleseizee", destination: URL(string: "https://www.instagram.com/deuxmilleseizee/")!)
                .foregroundColor(.secondary).fixedSize().help("Ouvrir Instagram")
            Logo()
        }
        .font(.callout).padding(.horizontal, 16).padding(.vertical, 10).frame(minHeight: 44)
    }

    private func choisir() {
        let p = NSOpenPanel()
        p.allowsMultipleSelection = true
        p.canChooseDirectories = true
        if p.runModal() == .OK { m.ajouter(p.urls) }
    }

    // le glisser deposer
    private func deposer(_ l: [NSItemProvider]) -> Bool {
        guard m.pret, !m.occupe else { return false }
        let groupe = DispatchGroup(), verrou = NSLock()
        var urls: [URL] = []
        for i in l {
            groupe.enter()
            _ = i.loadObject(ofClass: URL.self) { u, _ in
                if let u = u { verrou.lock(); urls.append(u); verrou.unlock() }
                groupe.leave()
            }
        }
        groupe.notify(queue: .main) { if !urls.isEmpty { m.ajouter(urls) } }
        return true
    }
}

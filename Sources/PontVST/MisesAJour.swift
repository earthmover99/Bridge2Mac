import SwiftUI
import PontCore

@MainActor
final class MisesAJour: ObservableObject {
    @Published var enCours = false
    @Published var avis: String?
    @Published var disponible: String?
    private var demarre = false
    private let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String

    func verifier(manuel: Bool = false) async {
        guard !enCours, manuel || !demarre else { return }
        demarre = true
        enCours = true
        avis = nil
        defer { enCours = false }
        do {
            guard let version else { throw URLError(.unknown) }
            let resultat = try await Publication.verifier(version)
            switch resultat {
            case .nouvelle(let numero):
                disponible = "Bridge2Mac \(numero) est disponible"
            case .memeVersion(let id):
                // Le premier contrôle de cette installation sert de référence.
                let date = try Bundle.main.executableURL?.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate
                let cle = "paquet.\(version).\(date?.timeIntervalSince1970 ?? 0)"
                let prefs = UserDefaults.standard
                if prefs.object(forKey: cle) == nil { prefs.set(id, forKey: cle) }
                disponible = prefs.integer(forKey: cle) == id ? nil : "Nouveau paquet pour Bridge2Mac \(version)"
            case .plusAncienne:
                disponible = nil
            }
            if manuel && disponible == nil { avis = "Bridge2Mac \(version) est à jour." }
        } catch {
            if manuel { avis = "Vérification impossible. Réessaie plus tard." }
        }
    }
}

struct BandeauMiseAJour: View {
    @ObservedObject var maj: MisesAJour
    var body: some View {
        if let texte = maj.avis ?? maj.disponible {
            HStack(spacing: 10) {
                Image(systemName: maj.avis == nil ? "arrow.down.circle.fill" : "info.circle")
                    .foregroundColor(.accentColor)
                Text(texte).font(.callout.weight(.medium))
                Spacer()
                if maj.avis == nil {
                    Link("Voir sur GitHub", destination: URL(string: "https://github.com/earthmover99/Bridge2Mac/releases/latest")!)
                }
                Button {
                    if maj.avis != nil { maj.avis = nil } else { maj.disponible = nil }
                } label: { Image(systemName: "xmark") }
                .buttonStyle(.plain).accessibilityLabel("Fermer")
            }
            .padding(.horizontal, 14).padding(.vertical, 10)
            .background(Color.accentColor.opacity(0.10))
        }
    }
}

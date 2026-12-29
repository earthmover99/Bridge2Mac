import Foundation

public struct Publication: Decodable {
    struct Paquet: Decodable {
        let name: String
        let state: String
        let id: Int
    }
    let tag_name: String
    let assets: [Paquet]

    public enum Resultat: Equatable {
        case nouvelle(String), memeVersion(Int), plusAncienne
    }

    public func comparer(avec locale: String) throws -> Resultat {
        let version = tag_name.hasPrefix("v") ? String(tag_name.dropFirst()) : tag_name
        func chiffres(_ texte: String) throws -> [Int] {
            var valeurs = try texte.split(separator: ".", omittingEmptySubsequences: false).map { partie -> Int in
                guard partie.allSatisfy({ $0.isASCII && $0.isNumber }), let n = Int(partie) else {
                    throw URLError(.cannotParseResponse)
                }
                return n
            }
            while valeurs.last == 0 { valeurs.removeLast() }
            return valeurs
        }
        let ici = try chiffres(locale), distante = try chiffres(version)
        guard let paquet = assets.first(where: { $0.name == "Bridge2Mac.pkg" && $0.state == "uploaded" }) else {
            throw URLError(.resourceUnavailable)
        }
        if ici == distante { return .memeVersion(paquet.id) }
        return ici.lexicographicallyPrecedes(distante) ? .nouvelle(version) : .plusAncienne
    }

    public static func verifier(_ locale: String) async throws -> Resultat {
        let url = URL(string: "https://api.github.com/repos/earthmover99/Bridge2Mac/releases/latest")!
        var requete = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 10)
        requete.setValue("Bridge2Mac/\(locale)", forHTTPHeaderField: "User-Agent")
        let (data, reponse) = try await URLSession.shared.data(for: requete)
        guard (reponse as? HTTPURLResponse)?.statusCode == 200 else { throw URLError(.badServerResponse) }
        return try JSONDecoder().decode(Self.self, from: data).comparer(avec: locale)
    }
}

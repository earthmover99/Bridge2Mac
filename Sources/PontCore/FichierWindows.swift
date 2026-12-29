import Foundation

// regarde dans le fichier si c un vrai VST2 et si c du 32 ou 64 bits
/// Ce qu'il faut savoir d'un .dll Windows : 32 ou 64 bits, et est-ce un plugin VST2 ?
public struct FichierWindows: Equatable {
    public let bits: Int
    public let exports: Set<String>
    public var estVST2: Bool { exports.contains("VSTPluginMain") || exports.contains("main") }

    public init?(url: URL) {
        guard let d = try? Data(contentsOf: url, options: .mappedIfSafe) else { return nil }
        self.init(donnees: d)
    }

    public init?(donnees d: Data) {
        func octet(_ o: Int) -> Int? { o >= 0 && o < d.count ? Int(d[d.startIndex + o]) : nil }
        func u16(_ o: Int) -> Int? {
            guard let a = octet(o), let b = octet(o + 1) else { return nil }
            return a | b << 8
        }
        func u32(_ o: Int) -> Int? {
            guard let a = u16(o), let b = u16(o + 2) else { return nil }
            return a | b << 16
        }
        guard u16(0) == 0x5A4D, let pe = u32(0x3C), u32(pe) == 0x4550,
              let machine = u16(pe + 4), let nbSections = u16(pe + 6), let tailleOpt = u16(pe + 20),
              let genre = u16(pe + 24) else { return nil }
        switch machine {
        case 0x014C: bits = 32
        case 0x8664: bits = 64
        default: return nil
        }
        let opt = pe + 24
        let dossiers = opt + (genre == 0x20B ? 112 : 96)
        var sections: [(debut: Int, taille: Int, fichier: Int)] = []
        for i in 0..<nbSections {
            let s = opt + tailleOpt + i * 40
            guard let v = u32(s + 8), let a = u32(s + 12), let r = u32(s + 16), let p = u32(s + 20) else { return nil }
            sections.append((a, max(v, r), p))
        }
        func position(_ rva: Int) -> Int? {
            for s in sections where rva >= s.debut && rva < s.debut + s.taille { return rva - s.debut + s.fichier }
            return nil
        }
        var noms = Set<String>()
        if let rva = u32(dossiers), rva != 0, let e = position(rva), let n = u32(e + 24), let t = u32(e + 32), let table = position(t) {
            for i in 0..<min(n, 20000) {
                guard let r = u32(table + 4 * i), var o = position(r) else { break }
                var nom: [UInt8] = []
                while let c = octet(o), c != 0, nom.count < 512 { nom.append(UInt8(c)); o += 1 }
                noms.insert(String(decoding: nom, as: UTF8.self))
            }
        }
        exports = noms
    }
}

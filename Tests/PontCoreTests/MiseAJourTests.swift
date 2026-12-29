import Foundation
import Testing
@testable import PontCore

@Test func versionsGitHub() throws {
    let json = #"{"tag_name":"v0.10","assets":[{"name":"Bridge2Mac.pkg","state":"uploaded","id":123}]}"#
    let publication = try JSONDecoder().decode(Publication.self, from: Data(json.utf8))
    #expect(try publication.comparer(avec: "0.9") == .nouvelle("0.10"))
    #expect(try publication.comparer(avec: "0.10.0") == .memeVersion(123))
    #expect(try publication.comparer(avec: "1.0") == .plusAncienne)
    #expect(throws: URLError.self) { try publication.comparer(avec: "inconnue") }
    let incomplete = Publication(tag_name: "v0.6", assets: [])
    #expect(throws: URLError.self) { try incomplete.comparer(avec: "0.5") }
}

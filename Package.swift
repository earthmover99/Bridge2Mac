// swift-tools-version:5.9
import PackageDescription

let package = Package(
    name: "PontVST",
    platforms: [.macOS(.v12)],
    targets: [
        .target(name: "PontCore"),
        .executableTarget(name: "PontVST", dependencies: ["PontCore"]),
        .executableTarget(name: "pontcli", dependencies: ["PontCore"], path: "Sources/pont"),
        .testTarget(name: "PontCoreTests", dependencies: ["PontCore"]),
    ]
)

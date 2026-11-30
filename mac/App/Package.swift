// swift-tools-version: 5.10
// The Sommelier app: a window over the sommelier command, for setting up games and choosing voices without the
// Terminal. mac/build-app.sh builds it into Sommelier.app with the payload inside.
import PackageDescription

let package = Package(
    name: "SommelierApp",
    platforms: [.macOS(.v14)],
    targets: [
        .executableTarget(name: "Sommelier", path: "Sources/Sommelier"),
    ]
)

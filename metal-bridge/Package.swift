// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "PyrowaveMetalBridge",
    platforms: [
        .macOS(.v14)
    ],
    products: [
        .library(
            name: "PyrowaveMetalBridge",
            type: .dynamic,
            targets: ["PyrowaveMetalBridge"]
        )
    ],
    dependencies: [
        .package(path: "../.deps/PyrowaveKit")
    ],
    targets: [
        .target(
            name: "PyrowaveMetalBridge",
            dependencies: [
                .product(name: "PyrowaveKit", package: "PyrowaveKit")
            ]
        )
    ]
)

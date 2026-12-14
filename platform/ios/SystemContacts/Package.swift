// swift-tools-version: 5.9

import PackageDescription

let package = Package(
    name: "SystemContacts",
    platforms: [
        .iOS(.v15),
    ],
    products: [
        .library(
            name: "SystemContacts",
            targets: ["SystemContacts"]
        ),
    ],
    targets: [
        .target(name: "SystemContacts"),
        .testTarget(
            name: "SystemContactsTests",
            dependencies: ["SystemContacts"]
        ),
    ]
)

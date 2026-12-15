import Foundation

/// The latest firmware that main's CI published as a GitHub Release (.github/workflows/m5.yml):
/// `firmware.bin` and `firmware.bin.sha256` (the `sha256sum` line for it).
public struct FirmwareRelease: Equatable, Sendable {
    /// The API answer for the latest release of the repository.
    public static let latestURL = URL(string: "https://api.github.com/repos/kuboon/my-stack-chan/releases/latest")!

    /// `firmware-<short sha>`.
    public var tag: String
    public var title: String
    public var published: Date?
    public var page: URL?
    public var firmware: Asset
    public var sha256: Asset

    public struct Asset: Equatable, Sendable {
        public var url: URL
        public var size: Int
    }

    /// Reads a release from GitHub's JSON. nil when it has no `firmware.bin` and `firmware.bin.sha256`.
    public init?(json: Data) {
        guard let release = try? Self.decoder.decode(Release.self, from: json) else { return nil }
        func asset(_ name: String) -> Asset? {
            release.assets.first { $0.name == name }.map { Asset(url: $0.browserDownloadURL, size: $0.size) }
        }
        guard let firmware = asset("firmware.bin"), let sha256 = asset("firmware.bin.sha256") else { return nil }
        tag = release.tagName
        title = release.name ?? release.tagName
        published = release.publishedAt
        page = release.htmlURL
        self.firmware = firmware
        self.sha256 = sha256
    }

    /// The hash in a `sha256sum` line ("<64 hex digits>  firmware.bin"), lowercased. nil if it has none.
    public static func sha256(fromChecksumFile text: String) -> String? {
        guard let first = text.split(whereSeparator: \.isWhitespace).first else { return nil }
        let hex = first.lowercased()
        guard hex.count == 64, hex.allSatisfy({ $0.isHexDigit }) else { return nil }
        return hex
    }

    private struct Release: Decodable {
        var tagName: String
        var name: String?
        var publishedAt: Date?
        var htmlURL: URL?
        var assets: [ReleaseAsset]

        enum CodingKeys: String, CodingKey {
            case tagName = "tag_name", name, publishedAt = "published_at", htmlURL = "html_url", assets
        }
    }

    private struct ReleaseAsset: Decodable {
        var name: String
        var size: Int
        var browserDownloadURL: URL

        enum CodingKeys: String, CodingKey {
            case name, size, browserDownloadURL = "browser_download_url"
        }
    }

    private static let decoder: JSONDecoder = {
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .iso8601
        return decoder
    }()
}

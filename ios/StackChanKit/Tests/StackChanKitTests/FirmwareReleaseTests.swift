import Foundation
import Testing
@testable import StackChanKit

private let release = #"""
{
  "tag_name": "firmware-03303c4",
  "name": "ファームウェア 03303c4",
  "published_at": "2026-12-15T06:20:00Z",
  "html_url": "https://github.com/kuboon/my-stack-chan/releases/tag/firmware-03303c4",
  "assets": [
    {"name": "firmware.bin.sha256", "size": 79,
     "browser_download_url": "https://github.com/kuboon/my-stack-chan/releases/download/firmware-03303c4/firmware.bin.sha256"},
    {"name": "firmware.bin", "size": 2919471,
     "browser_download_url": "https://github.com/kuboon/my-stack-chan/releases/download/firmware-03303c4/firmware.bin"}
  ]
}
"""#

@Test func readsTheLatestRelease() throws {
    let r = try #require(FirmwareRelease(json: Data(release.utf8)))
    #expect(r.tag == "firmware-03303c4")
    #expect(r.title == "ファームウェア 03303c4")
    #expect(r.published == Date(timeIntervalSince1970: 1_797_315_600))
    #expect(r.firmware.size == 2_919_471)
    #expect(r.firmware.url.lastPathComponent == "firmware.bin")
    #expect(r.sha256.url.lastPathComponent == "firmware.bin.sha256")
}

@Test func aReleaseWithoutFirmwareIsNotOne() {
    #expect(FirmwareRelease(json: Data(#"{"tag_name":"v1","assets":[]}"#.utf8)) == nil)
    #expect(FirmwareRelease(json: Data("not json".utf8)) == nil)
}

@Test func readsTheChecksumFile() {
    let hex = String(repeating: "ab", count: 32)
    #expect(FirmwareRelease.sha256(fromChecksumFile: "\(hex.uppercased())  firmware.bin\n") == hex)
    #expect(FirmwareRelease.sha256(fromChecksumFile: "\(hex)\n") == hex)
    #expect(FirmwareRelease.sha256(fromChecksumFile: "abc  firmware.bin") == nil)
    #expect(FirmwareRelease.sha256(fromChecksumFile: "") == nil)
}

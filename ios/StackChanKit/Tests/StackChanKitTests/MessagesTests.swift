import Foundation
import Testing
@testable import StackChanKit

@Test func parsesHello() {
    let m = DeviceMessage(json: #"{"type":"hello","nonce":"AAECAwQFBgcICQoLDA0ODw=="}"#)
    #expect(m == .hello(nonce: Data(0..<16)))
}

@Test func parsesDeviceEvents() {
    #expect(DeviceMessage(json: #"{"type":"listen.end"}"#) == .listenEnd(heard: nil))
    #expect(DeviceMessage(json: #"{"type":"touch","gesture":"swipe_forward"}"#) == .touch(gesture: "swipe_forward"))
    #expect(DeviceMessage(json: "not json") == nil)
}

@Test func danceMessages() {
    #expect(DeviceMessage(json: #"{"type":"dance.start"}"#) == .danceStart)
    #expect(DeviceMessage(json: #"{"type":"dance.end","reason":"quiet"}"#) == .danceEnd(reason: "quiet"))
    #expect(AppMessage.danceStart.json == #"{"type":"dance.start"}"#)
    #expect(AppMessage.danceEnd.json == #"{"type":"dance.end"}"#)
}

@Test func wakeMessages() {
    #expect(DeviceMessage(json: #"{"type":"wake","woke":true,"score":0.78,"kana":"すたっくちゃん","load":12}"#)
        == .wake(WakeReport(woke: true, score: 0.78, kana: "すたっくちゃん", load: 12)))
    #expect(DeviceMessage(json: #"{"type":"wake.state","on":true}"#) == .wakeState(on: true))
    #expect(AppMessage.wakeSet(on: false).json == #"{"on":false,"type":"wake.set"}"#)
}

@Test func ownVoiceMessages() {
    #expect(DeviceMessage(json: #"{"type":"ready","name":"stackchan-1A2B"}"#) == .ready(name: "stackchan-1A2B", canSay: false))
    #expect(DeviceMessage(json: #"{"type":"ready","name":"stackchan-1A2B","say":true}"#)
        == .ready(name: "stackchan-1A2B", canSay: true))
    #expect(DeviceMessage(json: #"{"type":"speak.done"}"#) == .speakDone(own: nil))
    #expect(DeviceMessage(json: #"{"type":"speak.done","say":{"first_ms":400,"audio_ms":2000,"synth_ms":1500,"internal_min":50000,"models":"flash"}}"#)
        == .speakDone(own: OwnVoiceReport(firstMs: 400, audioMs: 2000, synthMs: 1500, internalMin: 50000)))
    #expect(DeviceMessage(json: #"{"type":"speak.done","say":{"error":"out of memory"}}"#)
        == .speakDone(own: OwnVoiceReport(error: "out of memory", firstMs: 0, audioMs: 0, synthMs: 0, internalMin: 0)))
    #expect(AppMessage.speakStart(text: "はい", ownVoice: false).json == #"{"text":"はい","type":"speak.start"}"#)
    #expect(AppMessage.speakStart(text: "はい", ownVoice: true).json == #"{"text":"はい","type":"speak.start","voice":"device"}"#)
    #expect(AppMessage.say(text: "はい。").json == #"{"text":"はい。","type":"say"}"#)
}

@Test func parsesPhotos() {
    let json = #"{"type":"photo","width":640,"height":480,"ms":{"init":1,"warmup":2,"shot":3,"jpeg":4,"frames":[6,7]},"missed":5,"jpeg":"/9j/2Q=="}"#
    #expect(DeviceMessage(json: json) == .photo(
        jpeg: Data([0xFF, 0xD8, 0xFF, 0xD9]), width: 640, height: 480,
        timing: PhotoTiming(initMs: 1, warmupMs: 2, shotMs: 3, jpegMs: 4, frameMs: [6, 7], missed: 5)
    ))
    #expect(DeviceMessage(json: #"{"type":"photo","error":"busy"}"#) == .photoFailed(reason: "busy"))
}

@Test func parsesWifiMessages() {
    #expect(DeviceMessage(json: #"{"type":"wifi.networks","networks":[{"ssid":"home","rssi":-50,"secure":true}]}"#)
        == .wifiNetworks([WifiNetwork(ssid: "home", rssi: -50, secure: true)]))
    #expect(DeviceMessage(json: #"{"type":"wifi.result","ok":true,"ssid":"home","ip":"192.168.1.9"}"#)
        == .wifiJoined(ssid: "home", ip: "192.168.1.9"))
    #expect(DeviceMessage(json: #"{"type":"wifi.result","ok":false,"error":"wrong_password"}"#)
        == .wifiFailed(error: "wrong_password"))
    #expect(AppMessage.wifiConnect(ssid: "home", nonce: Data([0]), password: Data([1])).json
        == #"{"nonce":"AA==","password":"AQ==","ssid":"home","type":"wifi.connect"}"#)
}

@Test func encodesAppMessages() {
    #expect(AppMessage.face(.happy).json == #"{"expression":"happy","type":"face"}"#)
    #expect(AppMessage.state(thinking: true).json == #"{"state":"thinking","type":"state"}"#)
    #expect(AppMessage.speakEnd.json == #"{"type":"speak.end"}"#)
    #expect(AppMessage.photoTake(size: .qvga).json == #"{"size":"qvga","type":"photo.take"}"#)
}

@Test func looksWhereItIsTold() {
    #expect(LookDirection.right.yaw > 0 && LookDirection.left.yaw < 0)
    #expect(LookDirection.front.yaw == 0)
    #expect(LookDirection.up.pitch > LookDirection.front.pitch)
    #expect(LookDirection.front.pitch > LookDirection.down.pitch)
}

@Test func splitsSentencesAndTakesTheTag() {
    var p = ReplyParser()
    #expect(p.append("[hap").isEmpty)
    #expect(p.append("py]こんにちは！今日は") == ["こんにちは！"])
    #expect(p.expression == .happy)
    #expect(p.append("いい天気だね。") == ["今日はいい天気だね。"])
    #expect(p.append("また[sad]ね") == [])
    #expect(p.finish() == ["またね"])
    #expect(p.expression == .happy)
}

@Test func pcmRoundTrips() {
    let samples: [Int16] = [0, 1, -1, .max, .min]
    #expect(PCM.samples(from: PCM.data(from: samples)) == samples)
}

@Test func parsesHeardCommand() {
    let json = #"{"type":"listen.end","actions":[{"name":"nod","arguments":{"count":2}}],"accepted":true,"p_act":0.995,"kana":"うなずいて"}"#
    guard case .listenEnd(let heard?) = DeviceMessage(json: json) else {
        Issue.record("no heard command")
        return
    }
    #expect(heard.accepted)
    #expect(heard.names == ["nod"])
    #expect(heard.kana == "うなずいて")
    #expect(heard.actions == #"[{"arguments":{"count":2},"name":"nod"}]"#)
    #expect(abs(heard.pAct - 0.995) < 1e-9)
}

@Test func otaMessages() {
    #expect(AppMessage.otaBegin(size: 3, sha256: "ab").json == #"{"sha256":"ab","size":3,"type":"ota.begin"}"#)
    #expect(DeviceMessage(json: #"{"type":"ota.ready","token":"t1"}"#) == .otaReady(token: "t1"))
    #expect(DeviceMessage(json: #"{"type":"ota.result","ok":true}"#) == .otaResult(ok: true, error: nil))
    #expect(DeviceMessage(json: #"{"type":"ota.result","ok":false,"error":"sha256"}"#) == .otaResult(ok: false, error: "sha256"))
}

@Test func infoWithOta() throws {
    let json = #"{"name":"stackchan-1A2B","model":"K151","firmware":"0.2.0","paired":true,"wifi":"ap","built":"Nov  6 2026 10:00:00","ota_max_size":3932160}"#
    let info = try JSONDecoder().decode(DeviceInfo.self, from: Data(json.utf8))
    #expect(info.otaMaxSize == 3_932_160)
    #expect(info.built == "Nov  6 2026 10:00:00")
    let old = try JSONDecoder().decode(DeviceInfo.self, from: Data(#"{"name":"a","model":"K151","firmware":"0.1.0","paired":false}"#.utf8))
    #expect(old.otaMaxSize == nil)
}

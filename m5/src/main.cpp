// StackChan (K151) firmware, direct mode: the StackChan is a Wi-Fi AP and the paired iPad app is
// its brain (web/server/docs/protocol.md).
#include <Arduino.h>
#include <ArduinoJson.h>
#include <M5StackChan.h>
#include <esp_heap_caps.h>

#include "actions.h"
#include "app_link.h"
#include "audio.h"
#include "camera.h"
#include "commands.h"
#include "config.h"
#include "dance.h"
#include "net.h"
#include "ota.h"
#include "screen.h"
#include "settings.h"
#include "tts.h"

namespace {

enum class View { None, Setup, Pairing, Waiting, HomeUnpaired, HomePaired, Face };
View view = View::None;
uint32_t pressStarted = 0;
uint32_t lastIdleLook = 0;
uint32_t idleHoldUntil = 0;  // after a `look` from the app
uint32_t restartAt = 0;      // 0: no restart due
uint32_t listenEndDue = 0;   // 0: no listen.end waiting for the spoken-command result
uint32_t commandSessionUntil = 0;  // without an app: the face stays up until then
bool recording = false;            // between listen.start and the end of that recording
uint32_t headPressStarted = 0;     // when a hand was put on the head (0: not waiting for a hold)
bool headSwiped = false;           // the touch turned out to be a swipe, not a resting hand
bool headTalking = false;          // the recording was started by a hand on the head
bool danceMic = false;             // the microphone is on for the dance, not for the app

void sendFrame(const int16_t* samples, size_t count) {
    // While dancing, what the microphone hears stays here.
    if (danceMic) {
        dance::push(samples, count);
        return;
    }
    app_link::sendAudio(samples, count);
    commands::push(samples, count);
}

bool commandSession() { return commandSessionUntil && int32_t(commandSessionUntil - millis()) > 0; }

void speechDone() {
    screen::setMouth(0);
    JsonDocument doc;
    doc["type"] = "speak.done";
    tts::Report r;
    if (tts::takeReport(r)) {
        // In the StackChan's own voice: how fast it was made, and what memory was left.
        JsonObject own = doc["say"].to<JsonObject>();
        if (*r.error) own["error"] = r.error;
        own["first_ms"] = r.firstMs;
        own["audio_ms"] = r.audioMs;
        own["synth_ms"] = r.synthMs;
        own["internal_min"] = r.internalMin;
        own["models"] = r.modelsInPsram ? "psram" : "flash";
    }
    String json;
    serializeJson(doc, json);
    app_link::sendText(json);
}

/// Sends listen.end, with what the StackChan made of the recording itself when it has that.
void sendListenEnd(const commands::Result* heard) {
    listenEndDue = 0;
    JsonDocument doc;
    doc["type"] = "listen.end";
    if (heard) {
        JsonDocument calls;
        deserializeJson(calls, heard->actions);
        doc["actions"] = calls;
        doc["accepted"] = heard->accepted;
        doc["p_act"] = heard->pAct;
        doc["kana"] = heard->kana;
    }
    String json;
    serializeJson(doc, json);
    app_link::sendText(json);
}

void endDance(dance::End why);

void startListening() {
    // Without an app, a recording is for spoken commands only.
    if (!app_link::connected() && !commands::ready()) return;
    // Talking comes first: the dance ends.
    if (dance::active()) endDance(dance::End::Interrupted);
    if (audio::isSpeaking() || audio::isListening() || listenEndDue) return;
    audio::startListening();
    commands::start();
    recording = true;
    screen::setListening(true);
    app_link::sendText("{\"type\":\"listen.start\"}");
}

/// The recording is over, stopped by a tap or the app, or by itself at kMaxListenMs.
void recordingEnded() {
    recording = false;
    screen::setListening(false);
    if (commands::busy()) {
        // listen.end waits for the spoken-command result (about 0.5 s), so that the app knows
        // whether the StackChan already did what was asked.
        commands::finish();
        listenEndDue = millis() + config::kCommandWaitMs;
    } else {
        sendListenEnd(nullptr);
    }
}

void stopListening() {
    // The dance's microphone is not a recording (stopDanceMic()).
    if (danceMic || !audio::isListening()) return;
    audio::stopListening();
    // Flush the frames still in the microphone before the end marker.
    audio::update(sendFrame, speechDone);
    recordingEnded();
}

/// Stops the dance's microphone, passing on what it still holds.
void stopDanceMic() {
    if (!danceMic) return;
    audio::stopListening();
    audio::update(sendFrame, speechDone);
    danceMic = false;
}

void updateView();

void startDance() {
    if (view == View::Pairing) return;
    if (dance::active()) {
        // The app waits for this answer to know the dance is on.
        app_link::sendText("{\"type\":\"dance.start\"}");
        return;
    }
    // Talking comes first: a recording keeps going, and the dance does not start.
    if (recording || listenEndDue) return;
    if (!app_link::connected()) {
        // Without an app, the face comes up for the dance.
        commandSessionUntil = millis() + config::kCommandSessionMs;
        updateView();
    }
    dance::start();
    app_link::sendText("{\"type\":\"dance.start\"}");
}

void endDance(dance::End why) {
    if (!dance::active()) return;
    stopDanceMic();
    dance::stop();
    app_link::sendText(String("{\"type\":\"dance.end\",\"reason\":\"") + dance::endName(why) + "\"}");
}

/// While dancing, the microphone is on whenever nothing else needs it: it goes off for a speech
/// and comes back after it.
void updateDance() {
    if (!dance::active()) return;
    if (danceMic && !audio::isListening()) danceMic = false;  // a speech took the audio
    if (!danceMic && !audio::isSpeaking() && !audio::isListening() && !recording && !listenEndDue) {
        audio::startListening(0);
        danceMic = audio::isListening();
        if (danceMic) {
            dance::micStarted();
            screen::setExpression("happy");  // the speech may have changed the face
        }
    }
    dance::update();
    dance::End why;
    if (dance::takeEnded(why)) endDance(why);
}

/// A spoken command the StackChan is sure of runs here; the app hears about it in listen.end.
void handleHeard(const commands::Result& heard) {
    log_i("KoeAct: %s p_act=%.3f accepted=%d kana=%s tail=%ums", heard.actions.c_str(), heard.pAct,
          heard.accepted, heard.kana.c_str(), unsigned(heard.tailMs));
    if (heard.accepted) {
        actions::run(heard.actions);
        idleHoldUntil = millis() + config::kLookHoldMs;
    }
    if (!app_link::connected()) {
        screen::setBalloon(heard.accepted ? "" : "？");
        commandSessionUntil = millis() + config::kCommandSessionMs;
    }
    if (listenEndDue) sendListenEnd(&heard);
}

String joiningSsid;
String joiningPassword;

/// Answers `wifi.connect` once the attempt is over. Joined: saves it and restarts onto it.
void reportJoin(net::JoinResult result) {
    JsonDocument doc;
    doc["type"] = "wifi.result";
    doc["ok"] = result == net::JoinResult::Ok;
    const char* balloon = "";
    switch (result) {
        case net::JoinResult::Ok:
            doc["ssid"] = joiningSsid;
            doc["ip"] = net::joinAddress();
            settings::setHomeWifi(joiningSsid, joiningPassword);
            restartAt = millis() + config::kWifiRestartDelayMs;
            balloon = "つながったよ！さいきどうするね";
            break;
        case net::JoinResult::WrongPassword:
            doc["error"] = "wrong_password";
            balloon = "パスワードがちがうみたい";
            break;
        case net::JoinResult::NotFound:
            doc["error"] = "not_found";
            balloon = "その Wi-Fi がみつからないよ";
            break;
        default:
            doc["error"] = "timeout";
            balloon = "つながらなかったよ";
            break;
    }
    joiningPassword = "";
    // On the home Wi-Fi, a failed attempt left it: restart onto the saved one again.
    if (result != net::JoinResult::Ok && net::mode() == net::Mode::STA)
        restartAt = millis() + config::kWifiRestartDelayMs;
    String json;
    serializeJson(doc, json);
    app_link::sendText(json);
    screen::setBalloon(balloon);
}

void takePhoto(const char* size) {
    // The shot stops the loop for about a second, which recording and playback cannot afford.
    if (audio::isListening() || audio::isSpeaking()) {
        app_link::sendText("{\"type\":\"photo\",\"error\":\"busy\"}");
        return;
    }
    screen::setTakingPhoto(true);
    camera::Photo photo;
    bool taken = camera::capture(photo, !strcmp(size, "qvga") ? camera::Size::QVGA : camera::Size::VGA);
    screen::setTakingPhoto(false);
    if (!taken) {
        app_link::sendText("{\"type\":\"photo\",\"error\":\"camera\"}");
        return;
    }
    bool sent = app_link::sendPhoto(photo);
    free(photo.jpeg);
    if (!sent) app_link::sendText("{\"type\":\"photo\",\"error\":\"camera\"}");
}

/// The view the state calls for, drawn when it changes.
void updateView() {
    View want;
    bool home = net::mode() == net::Mode::STA;
    if (app_link::pairingState() == app_link::PairingState::Waiting) want = View::Pairing;
    else if (app_link::connected() || commandSession()) want = View::Face;
    else if (home) want = app_link::paired() ? View::HomePaired : View::HomeUnpaired;
    else want = app_link::paired() ? View::Waiting : View::Setup;
    if (want == view) return;
    view = want;
    String note = net::homeFailed() ? "Wi-Fi「" + net::homeSsid() + "」につながりませんでした" : "";
    switch (view) {
        case View::Setup: screen::showSetup(net::name(), net::apPassword(), note); break;
        case View::Pairing: screen::showPairingCode(app_link::pairingCode()); break;
        case View::Waiting: screen::showWaiting(net::name(), net::apPassword(), note); break;
        case View::HomeUnpaired:
        case View::HomePaired:
            screen::showOnHomeWifi(net::homeSsid(), net::hostname() + ".local", net::address(),
                                   view == View::HomePaired);
            break;
        case View::Face: screen::showFace(); break;
        default: break;
    }
}

void handleCommand(const app_link::Command& c) {
    using app_link::CommandType;
    switch (c.type) {
        case CommandType::ClientReady:
            M5StackChan.Motion.goHome(300);
            break;
        case CommandType::ClientGone:
            if (!danceMic) audio::stopListening();
            // A dance goes on without the app, on the face.
            if (dance::active()) commandSessionUntil = millis() + config::kCommandSessionMs;
            break;
        case CommandType::ListenStart: startListening(); break;
        case CommandType::ListenEnd: stopListening(); break;
        case CommandType::SpeakStart:
            if (danceMic) stopDanceMic();  // the dance goes on after the speech
            else if (audio::isListening()) stopListening();
            screen::setBalloon(c.text);
            break;
        case CommandType::SpeakEnd: break;
        case CommandType::Face: screen::setExpression(c.text); break;
        case CommandType::Look: {
            if (dance::active()) break;  // the dance moves the head
            int yaw = constrain(int(c.x * 600), -600, 600);
            int pitch = constrain(int(c.y * 900), 0, 900);
            M5StackChan.Motion.move(yaw, pitch, 400);
            idleHoldUntil = millis() + config::kLookHoldMs;
            break;
        }
        case CommandType::State:
            // The dance owns the face and the balloon; after a speech the app's idle would clear
            // them.
            if (dance::active()) break;
            screen::setThinking(!strcmp(c.text, "thinking"));
            break;
        case CommandType::PhotoTake: takePhoto(c.text); break;
        case CommandType::WifiScan: net::startScan(); break;
        case CommandType::WifiConnect:
            if (net::joining()) break;
            joiningSsid = c.text;
            joiningPassword = c.secret;
            net::startJoin(joiningSsid, joiningPassword);
            screen::setBalloon("つないでみるね");
            break;
        case CommandType::OtaDone: {
            JsonDocument doc;
            doc["type"] = "ota.result";
            doc["ok"] = c.text[0] == '\0';
            if (c.text[0]) doc["error"] = c.text;
            String json;
            serializeJson(doc, json);
            app_link::sendText(json);
            if (!c.text[0]) {
                screen::setBalloon("あたらしくなるよ");
                restartAt = millis() + config::kOtaRestartDelayMs;
            }
            break;
        }
        case CommandType::DanceStart: startDance(); break;
        case CommandType::DanceEnd: endDance(dance::End::Stopped); break;
        case CommandType::WifiForget:
            settings::clearHomeWifi();
            restartAt = millis() + config::kWifiRestartDelayMs;
            screen::setBalloon("Wi-Fi をわすれたよ");
            break;
    }
}

void listenFromTouch();

void handleTouch() {
    auto t = M5.Touch.getDetail();
    if (t.wasPressed()) pressStarted = millis();
    if (t.isPressed() && pressStarted && millis() - pressStarted > config::kUnpairHoldMs) {
        pressStarted = 0;
        endDance(dance::End::Stopped);
        audio::stopListening();
        app_link::unpair();
        return;
    }
    if (!t.wasClicked()) return;
    if (view == View::Pairing) {
        switch (screen::pairingButtonAt(t.x, t.y)) {
            case screen::Button::Approve: app_link::approvePairing(); break;
            case screen::Button::Cancel: app_link::rejectPairing(); break;
            default: break;
        }
    } else if (view == View::Face && dance::active()) {
        endDance(dance::End::Stopped);  // a tap on the screen stops the dance
    } else if (view == View::Face && audio::isListening()) {
        stopListening();
    } else {
        listenFromTouch();
    }
}

/// A touch asks to be heard. On the face, it listens; without an app, on the setup screens, it
/// shows the face and listens for a spoken command.
void listenFromTouch() {
    if (view == View::Pairing) return;
    if (view != View::Face) {
        if (!commands::ready()) return;
        commandSessionUntil = millis() + config::kCommandSessionMs;
        updateView();
    }
    startListening();
}

void handleBodyTouch() {
    auto& ts = M5StackChan.TouchSensor;
    const char* gesture = nullptr;
    if (ts.wasSwipedForward()) gesture = "swipe_forward";
    else if (ts.wasSwipedBackward()) gesture = "swipe_backward";
    // A hand that rested on the head to talk is not a tap, even if the library calls it a click.
    else if (ts.wasClicked() && !headTalking) gesture = "tap";
    // Stroking the head forward starts the dance, and again stops it.
    if (gesture && !strcmp(gesture, "swipe_forward")) {
        if (dance::active()) endDance(dance::End::Stopped);
        else startDance();
    }
    if (!gesture || !app_link::connected()) return;
    app_link::sendText(String("{\"type\":\"touch\",\"gesture\":\"") + gesture + "\"}");
}

/// A hand resting on the head: it listens while the hand stays, and ends the recording when the
/// hand goes. A short touch is still a tap, and a stroke a swipe (handleBodyTouch).
void handleHeadHold() {
    auto& ts = M5StackChan.TouchSensor;
    if (ts.wasPressed()) {
        headPressStarted = millis();
        headSwiped = false;
    }
    if (ts.wasSwiped()) headSwiped = true;
    if (ts.isPressed() && headPressStarted && !headSwiped &&
        millis() - headPressStarted >= config::kHeadHoldMs) {
        headPressStarted = 0;  // once per touch
        listenFromTouch();
        headTalking = audio::isListening();
    }
    if (ts.wasReleased()) {
        headPressStarted = 0;
        if (headTalking) {
            headTalking = false;
            if (audio::isListening()) stopListening();
        }
    }
}

/// Now and then, look somewhere else, as a living thing would.
void idleMotion() {
    if (view != View::Face || dance::active() || audio::isSpeaking() || audio::isListening() || actions::moving())
        return;
    if (millis() - lastIdleLook < 8000 || int32_t(idleHoldUntil - millis()) > 0) return;
    lastIdleLook = millis();
    M5StackChan.Motion.move(random(-300, 301), random(100, 401), 150);
}

}  // namespace

void logHeap(const char* where) {
    log_i("heap %s: internal free %u (largest %u), psram free %u", where,
          unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
          unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
          unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}

void setup() {
    // The first log creates stdio's lock; do it while there is memory, not in an out-of-memory
    // path where creating it fails and abort()s.
    logHeap("boot");
    M5StackChan.begin();
    settings::begin();
    screen::begin();
    audio::begin();
    net::begin(screen::showJoining);
    app_link::begin();
    // After Wi-Fi: ESP-DL takes internal RAM first while loading, and Wi-Fi needs its share.
    logHeap("before commands");
    commands::begin();
    logHeap("after commands");
    net::startMdns();
    logHeap("after mdns");
    tts::begin();
}

void loop() {
    M5StackChan.update();
    app_link::update();

    app_link::Command c;
    while (app_link::poll(c)) {
        handleCommand(c);
        memset(c.secret, 0, sizeof c.secret);
    }

    net::update();
    ota::update();
    String networks;
    if (net::scanResult(networks)) app_link::sendText(networks);
    net::JoinResult joined = net::takeJoinResult();
    if (joined != net::JoinResult::None) reportJoin(joined);
    if (restartAt && int32_t(millis() - restartAt) >= 0) ESP.restart();

    updateView();
    handleTouch();
    handleBodyTouch();
    handleHeadHold();

    audio::update(sendFrame, speechDone);
    if (audio::isSpeaking()) screen::setMouth(audio::speechLevel());
    updateDance();

    if (recording && !audio::isListening()) recordingEnded();
    commands::Result heard;
    if (commands::poll(heard)) handleHeard(heard);
    if (listenEndDue && int32_t(millis() - listenEndDue) >= 0) sendListenEnd(nullptr);
    // Without an app, the face stays while something is going on.
    if (commandSessionUntil && (audio::isListening() || commands::busy() || actions::moving() || dance::active()))
        commandSessionUntil = max(commandSessionUntil, uint32_t(millis() + 2000));
    if (commandSessionUntil && !commandSession()) commandSessionUntil = 0;

    actions::update();
    idleMotion();
    delay(1);
}

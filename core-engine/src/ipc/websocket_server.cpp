// core-engine/src/ipc/websocket_server.cpp
#include "ipc/websocket_server.hpp"
#include <iostream>

namespace macms::ipc {

WebSocketDaemon::WebSocketDaemon(system::ThermalMonitor& thermal, 
                                 system::ProfileManager& profile, 
                                 timer::SessionTracker& tracker)
    : thermal_(thermal),
      profile_(profile),
      tracker_(tracker),
      isRunning_(false) {
#ifdef _WIN32
    // [Step 1] Initialize Winsock before creating the WebSocket server.
    ix::initNetSystem();
#endif
}

WebSocketDaemon::~WebSocketDaemon() {
    // [Step 1] Stop the server before releasing networking resources.
    stop();
#ifdef _WIN32
    ix::uninitNetSystem();
#endif
}

bool WebSocketDaemon::start(int port) {
    // [Step 1] Avoid starting a second server if this daemon is already running.
    if (isRunning_) return true;

    // [Step 2] Create a server bound to localhost on the requested port.
    server_ = std::make_unique<ix::WebSocketServer>(port, "127.0.0.1");
    
    // [Step 3] Register a callback that runs whenever a client connects.
    server_->setOnConnectionCallback([this](std::weak_ptr<ix::WebSocket> webSocket, 
                                            std::shared_ptr<ix::ConnectionState> connectionState) {
        auto ws = webSocket.lock();
        if (ws) {
            std::cout << "\n[MacMSD] >>> React UI Connected! (" << connectionState->getRemoteIp() << ")\n";
            
            // [Step 4] Handle incoming messages and report WebSocket errors for this client.
            ws->setOnMessageCallback([this](const ix::WebSocketMessagePtr& msg) {
                if (msg->type == ix::WebSocketMessageType::Message) {
                    std::cout << "[MacMSD] >>> INCOMING CLICK FROM UI: " << msg->str << "\n";
                    handleMessage(msg);
                }
                else if (msg->type == ix::WebSocketMessageType::Error) {
                    std::cerr << "[MacMSD] WebSocket Error: " << msg->errorInfo.reason << "\n";
                }
            });
        }
    });

    // [Step 5] Bind the socket and begin listening; report failure if the port is unavailable.
    auto res = server_->listen();
    if (!res.first) {
        std::cerr << "[MacMSD] FATAL: Failed to bind to port " << port << " - " << res.second << "\n";
        return false;
    }

    // [Step 6] Start accepting connections and record that startup succeeded.
    server_->start();
    isRunning_ = true;
    std::cout << "[MacMSD] IPC Server running on ws://127.0.0.1:" << port << "\n";
    return true;
}

void WebSocketDaemon::stop() {
    if (isRunning_) {
        if (server_) server_->stop();
        ix::uninitNetSystem();
        isRunning_ = false;
    }
}

void WebSocketDaemon::broadcastMetrics() {
    if (!isRunning_ || !server_ || server_->getClients().empty()) return;

    auto thermals = thermal_.getSystemThermals();
    if (!thermals) return;

    nlohmann::json payload = {
        {"type", "metrics"},
        {"data", {
            {"cpuTemp", thermals->cpuTemp},
            {"gpuTemp", thermals->gpuTemp},
            {"fanLeftRpm", thermals->fanLeftRpm},
            {"fanRightRpm", thermals->fanRightRpm},
            {"customLeftRpm", profile_.getCustomLeftRpm()},   // [ADDED]
            {"customRightRpm", profile_.getCustomRightRpm()}, // [ADDED]
            {"profile", profile_.getProfileName()},
            {"sessionActive", tracker_.isSessionActive()},
            {"sessionDurationMin", tracker_.getActiveDurationMinutes()},
            {"onACPower", profile_.isOnACPower()}
        }}
    };

    std::string msg = payload.dump();
    for (auto client : server_->getClients()) {
        client->sendText(msg);
    }
}

void WebSocketDaemon::handleMessage(const ix::WebSocketMessagePtr& msg) {
    try {
        auto json = nlohmann::json::parse(msg->str);
        if (json["type"] == "setProfile") {
            std::string p = json["profile"];
            std::cout << "[MacMSD] >>> Executing hardware profile switch to: " << p << "\n";
            
            if (p == "Silent") profile_.setProfile(system::PowerProfile::Silent);
            else if (p == "Normal") profile_.setProfile(system::PowerProfile::Normal);
            else if (p == "Performance") profile_.setProfile(system::PowerProfile::Performance);
            else if (p == "Maximum") profile_.setProfile(system::PowerProfile::Maximum); // [!] ,true deleted.
            else if (p == "Manual") {
                // [ADDED] Re-engage Manual mode using the last saved Left/Right slider values.
                profile_.setCustomFanSpeeds(profile_.getCustomLeftRpm(), profile_.getCustomRightRpm());
            }
        } else if (json["type"] == "setCustomFanSpeeds") {
            // [ADDED] Handle real-time Left (F0) and Right (F1) RPM slider adjustments from React.
            int leftRpm = json.value("leftRpm", profile_.getCustomLeftRpm());
            int rightRpm = json.value("rightRpm", profile_.getCustomRightRpm());
            profile_.setCustomFanSpeeds(leftRpm, rightRpm);
        }
    } catch (const std::exception& e) {
        std::cerr << "[MacMSD] >>> FATAL JSON ERROR: " << e.what() << "\n";
    }
}

} // end of namespace macms::ipc
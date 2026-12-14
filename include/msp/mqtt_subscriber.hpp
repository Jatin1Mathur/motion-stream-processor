/// @file mqtt_subscriber.hpp
/// @brief RAII wrapper around a libmosquitto client that subscribes to one topic filter.
#pragma once

#include <atomic>
#include <functional>
#include <string>

struct mosquitto;
struct mosquitto_message;

namespace msp {

/// @brief Connection settings for the broker.
struct MqttConfig {
    std::string host = "localhost";  ///< broker host name or IP
    int port = 1883;                 ///< broker port
    std::string topic = "imu/+";  ///< '+' matches one level: imu/&lt;device_id&gt;
    int qos = 1;                  ///< at-least-once; duplicates are removed by seq
    std::string client_id = "msp-processor";  ///< must be unique per broker
    int keepalive_s = 30;  ///< ping interval; the broker drops silent clients after 1.5x
    std::string username;  ///< optional broker login
    std::string password;  ///< optional broker password
};

/// @brief Subscribes to a topic filter and calls a handler for every message.
///
/// libmosquitto runs its network loop in its own thread (loop_start). The
/// handler is called on that thread, so it must be fast and thread-safe:
/// Pipeline::submit() only moves the payload into a queue.
///
/// The subscription is (re)sent in the on-connect callback, so after an
/// automatic reconnect the client is subscribed again.
class MqttSubscriber {
public:
    /// Called on the network thread for every message.
    using Handler = std::function<void(std::string topic, std::string payload)>;

    /// @brief Creates the client; nothing is sent until start().
    MqttSubscriber(MqttConfig cfg, Handler handler);
    ~MqttSubscriber();

    MqttSubscriber(const MqttSubscriber&) = delete;
    MqttSubscriber& operator=(const MqttSubscriber&) = delete;

    /// @brief Connects (asynchronously) and starts the network thread.
    void start();
    /// @brief Disconnects and joins the network thread. Idempotent.
    void stop();

    /// @brief True while a broker connection is established.
    bool connected() const { return connected_.load(); }

private:
    static void on_connect(struct mosquitto*, void* self, int rc);
    static void on_disconnect(struct mosquitto*, void* self, int rc);
    static void on_message(struct mosquitto*, void* self, const struct mosquitto_message* msg);

    MqttConfig cfg_;
    Handler handler_;
    struct mosquitto* client_ = nullptr;
    std::atomic<bool> connected_{false};
    bool running_ = false;
};

}  // namespace msp

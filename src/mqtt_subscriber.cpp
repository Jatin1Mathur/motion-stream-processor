#include "msp/mqtt_subscriber.hpp"

#include <mosquitto.h>

#include <mutex>
#include <stdexcept>

#include "msp/log.hpp"

namespace msp {

namespace {
// mosquitto_lib_init/cleanup are process-wide; reference-count them.
std::mutex g_lib_mutex;
int g_lib_users = 0;

void lib_acquire() {
    std::lock_guard<std::mutex> lock(g_lib_mutex);
    if (g_lib_users++ == 0) mosquitto_lib_init();
}
void lib_release() {
    std::lock_guard<std::mutex> lock(g_lib_mutex);
    if (--g_lib_users == 0) mosquitto_lib_cleanup();
}
}  // namespace

MqttSubscriber::MqttSubscriber(MqttConfig cfg, Handler handler)
    : cfg_(std::move(cfg)), handler_(std::move(handler)) {
    lib_acquire();
    client_ = mosquitto_new(cfg_.client_id.c_str(), /*clean_session=*/true, this);
    if (!client_) {
        lib_release();
        throw std::runtime_error("mosquitto_new failed");
    }
    mosquitto_connect_callback_set(client_, &MqttSubscriber::on_connect);
    mosquitto_disconnect_callback_set(client_, &MqttSubscriber::on_disconnect);
    mosquitto_message_callback_set(client_, &MqttSubscriber::on_message);
    mosquitto_reconnect_delay_set(client_, 1, 30, /*exponential=*/true);
    if (!cfg_.username.empty()) {
        mosquitto_username_pw_set(client_, cfg_.username.c_str(),
                                  cfg_.password.empty() ? nullptr : cfg_.password.c_str());
    }
}

MqttSubscriber::~MqttSubscriber() {
    stop();
    mosquitto_destroy(client_);
    lib_release();
}

void MqttSubscriber::start() {
    if (running_) return;
    // connect_async + loop_start: the loop thread retries until the broker is up,
    // so the processor can start before the broker (useful in containers).
    int rc = mosquitto_connect_async(client_, cfg_.host.c_str(), cfg_.port, cfg_.keepalive_s);
    if (rc != MOSQ_ERR_SUCCESS) {
        log::warn("mqtt: initial connect to ", cfg_.host, ":", cfg_.port, " failed (",
                  mosquitto_strerror(rc), "), will keep retrying");
    }
    rc = mosquitto_loop_start(client_);
    if (rc != MOSQ_ERR_SUCCESS) {
        throw std::runtime_error(std::string("mosquitto_loop_start: ") + mosquitto_strerror(rc));
    }
    running_ = true;
}

void MqttSubscriber::stop() {
    if (!running_) return;
    running_ = false;
    mosquitto_disconnect(client_);
    mosquitto_loop_stop(client_, /*force=*/false);
    connected_ = false;
}

void MqttSubscriber::on_connect(struct mosquitto* m, void* self, int rc) {
    auto* s = static_cast<MqttSubscriber*>(self);
    if (rc != 0) {
        log::warn("mqtt: connection refused: ", mosquitto_connack_string(rc));
        return;
    }
    s->connected_ = true;
    const int sub = mosquitto_subscribe(m, nullptr, s->cfg_.topic.c_str(), s->cfg_.qos);
    if (sub != MOSQ_ERR_SUCCESS) {
        log::error("mqtt: subscribe failed: ", mosquitto_strerror(sub));
        return;
    }
    log::info("mqtt: connected to ", s->cfg_.host, ":", s->cfg_.port, ", subscribed to '",
              s->cfg_.topic, "' (QoS ", s->cfg_.qos, ")");
}

void MqttSubscriber::on_disconnect(struct mosquitto*, void* self, int rc) {
    auto* s = static_cast<MqttSubscriber*>(self);
    s->connected_ = false;
    if (rc != 0) log::warn("mqtt: connection lost (", mosquitto_strerror(rc), "), reconnecting");
}

void MqttSubscriber::on_message(struct mosquitto*, void* self, const struct mosquitto_message* msg) {
    auto* s = static_cast<MqttSubscriber*>(self);
    if (!msg || !msg->topic) return;
    std::string payload;
    if (msg->payloadlen > 0) {
        payload.assign(static_cast<const char*>(msg->payload),
                       static_cast<std::size_t>(msg->payloadlen));
    }
    s->handler_(msg->topic, std::move(payload));
}

}  // namespace msp

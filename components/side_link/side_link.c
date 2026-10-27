#include "side_link.h"

#include "cluster_wireless.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

/* The node reports about every 500 ms. */
#define CLIMATE_STATE_TIMEOUT_US 2000000LL

static portMUX_TYPE climate_lock = portMUX_INITIALIZER_UNLOCKED;
static cluster_climate_state_t climate_state;
static int64_t climate_received_us;

void side_link_store_climate(const cluster_frame_view_t *view)
{
    cluster_climate_state_t state;
    if (cluster_climate_state_decode(view->payload, view->payload_size,
                                     &state) != CLUSTER_PROTOCOL_OK) {
        return;
    }
    taskENTER_CRITICAL(&climate_lock);
    climate_state = state;
    climate_received_us = esp_timer_get_time();
    taskEXIT_CRITICAL(&climate_lock);
}

static void climate_get_state(side_climate_state_t *state)
{
    taskENTER_CRITICAL(&climate_lock);
    const cluster_climate_state_t copy = climate_state;
    const int64_t received_us = climate_received_us;
    taskEXIT_CRITICAL(&climate_lock);
    *state = (side_climate_state_t){
        .online = copy.connected && received_us != 0 &&
                  esp_timer_get_time() - received_us < CLIMATE_STATE_TIMEOUT_US,
        .fan = copy.target_fan,
        .temp = copy.target_temp,
        .mode = copy.target_mode,
    };
}

static void climate_set(cluster_knob_command_code_t code, uint8_t value)
{
    const cluster_knob_command_t command = {
        .code = code,
        .flags = CLUSTER_KNOB_COMMAND_CONFIRM,
        .value = value,
    };
    uint8_t payload[CLUSTER_KNOB_COMMAND_PAYLOAD_SIZE];
    if (cluster_knob_command_encode(&command, payload, sizeof(payload)) ==
        CLUSTER_PROTOCOL_OK) {
        cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_CENTER,
                                      CLUSTER_MSG_KNOB_COMMAND, payload,
                                      sizeof(payload));
    }
}

const side_climate_backend_t side_link_climate = {
    .get_state = climate_get_state,
    .set = climate_set,
};

void side_link_set_compressor(bool on)
{
    const cluster_air_ride_command_t command = {
        .code = on ? CLUSTER_AIR_RIDE_COMPRESSOR_ON
                   : CLUSTER_AIR_RIDE_COMPRESSOR_OFF,
    };
    uint8_t payload[CLUSTER_AIR_RIDE_COMMAND_PAYLOAD_SIZE];
    if (cluster_air_ride_command_encode(&command, payload, sizeof(payload)) ==
        CLUSTER_PROTOCOL_OK) {
        cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_CENTER,
                                      CLUSTER_MSG_AIR_RIDE_COMMAND, payload,
                                      sizeof(payload));
    }
}

void side_link_report_view(cluster_display_target_t self,
                           cluster_display_view_t view)
{
    const cluster_display_mode_t mode = {.target = self, .view = view};
    uint8_t payload[CLUSTER_DISPLAY_MODE_PAYLOAD_SIZE];
    if (cluster_display_mode_encode(&mode, payload, sizeof(payload)) ==
        CLUSTER_PROTOCOL_OK) {
        cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_CENTER,
                                      CLUSTER_MSG_DISPLAY_MODE, payload,
                                      sizeof(payload));
    }
}

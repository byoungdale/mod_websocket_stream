#ifndef MWS_TRANSPORT_TIMERS_H
#define MWS_TRANSPORT_TIMERS_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
	MWS_WS_KEEPALIVE_NONE = 0,
	MWS_WS_KEEPALIVE_SEND_PING,
	MWS_WS_KEEPALIVE_TIMED_OUT
} mws_ws_keepalive_action_t;

typedef struct {
	uint32_t ping_interval_ms;
	uint32_t pong_timeout_ms;
	int64_t last_activity_at_us;
	int64_t next_ping_at_us;
	int64_t pong_deadline_us;
	bool active;
	bool ping_queued;
	bool ping_pending;
} mws_ws_keepalive_t;

void mws_deadline_add(int64_t *earliest_deadline_us, int64_t deadline_us);
int mws_deadline_to_timeout_ms(
		int64_t now_us,
		int64_t earliest_deadline_us,
		int max_timeout_ms);

void mws_ws_keepalive_reset(
		mws_ws_keepalive_t *keepalive,
		uint32_t ping_interval_ms,
		uint32_t pong_timeout_ms);
void mws_ws_keepalive_on_open(
		mws_ws_keepalive_t *keepalive,
		int64_t now_us);
void mws_ws_keepalive_on_inbound_activity(
		mws_ws_keepalive_t *keepalive,
		int64_t now_us);
void mws_ws_keepalive_on_ping_sent(mws_ws_keepalive_t *keepalive);
bool mws_ws_keepalive_ping_queued(const mws_ws_keepalive_t *keepalive);
mws_ws_keepalive_action_t mws_ws_keepalive_poll(
		mws_ws_keepalive_t *keepalive,
		int64_t now_us);
int64_t mws_ws_keepalive_next_deadline_us(
		const mws_ws_keepalive_t *keepalive);

#endif

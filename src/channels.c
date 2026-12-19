#include "channels.h"
#include <string.h>

typedef struct {
    int channel_index;
    ProtoFrame frame;
    char label[48];

    bool set_output;
    bool output_value;
    bool set_level;
    int level_value;
    bool set_mode;
    uint8_t mode_value;
    bool set_band;
    uint8_t band_value;
} SendRequest;

#define QUEUE_CAP 32

static Connection *g_conn;
static ChannelState g_channels[MAX_CHANNELS];

static SendRequest g_queue[QUEUE_CAP];
static int g_queue_head;
static int g_queue_len;

static bool g_inflight;
static DWORD g_settle_deadline;
static SendRequest g_inflight_req;

/* What the last thing actually QUEUED for each channel asked for -
 * distinct from ChannelState's own output_on/level, which only update
 * once a queued send has gone out and settled (see CHANNEL_SEND_SETTLE_MS),
 * up to 300ms behind. channel_set_level()/channel_turn_output_on()/
 * channel_turn_output_off() use this to skip re-enqueueing a request
 * that's already the last one queued for that channel - without it,
 * the gauge's drag handler (which calls channel_set_level() on every
 * single WM_MOUSEMOVE tick, dozens of times a second) floods the one-
 * at-a-time 300ms-per-item queue with duplicates of the exact same
 * command, and the UI feels stuck "catching up" for seconds after you
 * let go. -1 (unknown) until the first real send for that channel this
 * run - a value restored from .ini via channel_restore_saved() is
 * deliberately NOT reflected here, since that's remembered UI state,
 * not something actually sent to the hardware yet (see that function's
 * comment). */
static int g_last_queued_output[MAX_CHANNELS]; /* -1 unknown, 0 off, 1 on */
static int g_last_queued_level[MAX_CHANNELS];  /* -1 unknown, else LEVEL_* */
static int g_last_queued_mode[MAX_CHANNELS];   /* -1 none queued, else PROTO_MODE_* */
static int g_last_queued_band[MAX_CHANNELS];   /* -1 none queued, else BAND_* */
static void (*g_tx_hook)(int index, long code);

void channels_set_tx_hook(void (*hook)(int index, long code)) {
    g_tx_hook = hook;
}

/* ECM's UL/DL Signal Control values, byte for byte from the frames its
 * Transit.dll builds for its X#UL<n>/X#DL<n> tokens (decoded from the
 * 2026-12-01 build): centre MHz and bandwidth MHz (which encode to the
 * same bandwidth codes ECM sends - 02/01/02/03/03/01). Power is always
 * 00 (High) in those frames. Index = unit - 1; 0/0 = no split band. */
static const int SPLIT_BAND_MHZ[MAX_CHANNELS][2][2] = {
    /* UL {freq, bw}, DL {freq, bw} */
    {{725, 50}, {780, 50}},     /* Unit 1 */
    {{829, 20}, {874, 20}},     /* Unit 2 */
    {{889, 50}, {942, 50}},     /* Unit 3 */
    {{0, 0}, {0, 0}},           /* Unit 4 */
    {{1747, 100}, {1842, 100}}, /* Unit 5 */
    {{1950, 100}, {2140, 100}}, /* Unit 6 */
    {{2310, 20}, {2325, 20}},   /* Unit 7 - TDD (T1/T2) */
    {{0, 0}, {0, 0}}, {{0, 0}, {0, 0}}, {{0, 0}, {0, 0}}, {{0, 0}, {0, 0}},
    {{0, 0}, {0, 0}}, {{0, 0}, {0, 0}}, {{0, 0}, {0, 0}}, {{0, 0}, {0, 0}},
    {{0, 0}, {0, 0}},
};
#define TDD_BAND_INDEX 6 /* Unit 7 */

void channels_init(Connection *conn) {
    int i;
    g_conn = conn;
    g_queue_head = 0;
    g_queue_len = 0;
    g_inflight = false;

    for (i = 0; i < MAX_CHANNELS; i++) {
        g_channels[i].address = (uint8_t)(i + 1);
        g_channels[i].output_on = false;
        g_channels[i].level = LEVEL_OFF;
        g_channels[i].last_level = LEVEL_LOW;
        g_channels[i].mode = PROTO_MODE_WHITE_NOISE;
        g_channels[i].band = BAND_FULL;
        g_channels[i].busy = false;
        g_channels[i].unconfirmed = false;
        lstrcpynA(g_channels[i].last_command, "-", (int)sizeof(g_channels[i].last_command));
        g_last_queued_output[i] = -1;
        g_last_queued_level[i] = -1;
        g_last_queued_mode[i] = -1;
        g_last_queued_band[i] = -1;
    }
}

uint8_t channel_effective_mode(int index) {
    if (g_last_queued_mode[index] >= 0) {
        return (uint8_t)g_last_queued_mode[index];
    }
    return g_channels[index].mode;
}

/* Restores a saved mode/level/output_on from the .ini directly into
 * channel state, without going through channel_set_mode()/
 * channel_turn_output_on() - those queue a real serial send, which would
 * be wrong here: there's no connection open yet at load time, and this
 * is just the app remembering what it already believed last time, not
 * commanding anything new. Matches the reference app's channelStore -
 * restoring output_on into state is NOT the same as re-arming RF: the
 * amplifier hardware holds its own last commanded state independently,
 * so this only makes the UI honest about what's actually still running
 * out there, without sending a single byte to get there. */
void channel_restore_saved(int index, uint8_t mode, int last_level, bool output_on) {
    if (last_level < LEVEL_LOW || last_level > LEVEL_HIGH) {
        return;
    }
    if (mode >= PROTO_MODE_COUNT) {
        return;
    }
    g_channels[index].mode = mode;
    g_channels[index].last_level = last_level;
    g_channels[index].output_on = output_on;
    g_channels[index].level = output_on ? last_level : LEVEL_OFF;
}

const ChannelState *channels_get(int index) {
    return &g_channels[index];
}

int channel_level_power_db(int level) {
    switch (level) {
        case LEVEL_LOW:    return -12;
        case LEVEL_MEDIUM: return -6;
        case LEVEL_HIGH:   return 0;
        default:           return 0;
    }
}

/* Each channel's real, fixed operating band (Unit 1..16), given as
 * exact low-high MHz ranges:
 *   1: 703-803    5: 1710-1880   9: 2400-2500   13: 5150-5350
 *   2: 824-894    6: 1920-2170  10: 3300-3450   14: 5350-5550
 *   3: 880-960    7: 2300-2350  11: 3450-3650   15: 5550-5750
 *   4: 1427-1512  8: 2350-2400  12: 3650-3800   16: 5750-6000
 * CHANNEL_FREQ_MHZ is each range's center (rounded to the nearest MHz
 * where the range is an odd width, e.g. Unit 4's 1427-1512 centers on
 * 1469.5, sent as 1470) - confirmed real values, not a shared guess
 * like the old CHANNEL_BLIND_FREQ_MHZ default this replaced. */
static const int CHANNEL_FREQ_MHZ[MAX_CHANNELS] = {
    753, 859, 920, 1470, 1795, 2045, 2325, 2375,
    2450, 3375, 3550, 3725, 5250, 5450, 5650, 5875
};

int channel_freq_mhz(int index) {
    return CHANNEL_FREQ_MHZ[index];
}

/* Each channel's real bandwidth (the range widths above), rounded to
 * the nearest of the protocol's 8 supported codes (see
 * proto_bandwidth_code() in protocol.c) where the real width isn't
 * exactly one of them - the hardware has no code for an arbitrary
 * width, and proto_build_signal_control() rejects anything that
 * doesn't match the table exactly. Units 2/3/4/5 are the ones that
 * needed rounding:
 *   1: 100 (exact)        5: 170 -> 150 (real range 1710-1880)
 *   2: 70  -> 50 (real range 824-894)     6: 250 (exact)
 *   3: 80  -> 100 (real range 880-960)    7-16: all exact
 *   4: 85  -> 100 (real range 1427-1512)
 * so units 2/3/4/5 transmit a band slightly narrower/wider than their
 * true range - flagged here rather than silently rounded, since it's
 * a real (if small) mismatch from the actual hardware band. */
static const int CHANNEL_BANDWIDTH_MHZ[MAX_CHANNELS] = {
    100, 50, 100, 100, 150, 250, 50, 50,
    100, 150, 200, 150, 200, 200, 200, 250
};

int channel_bandwidth_mhz(int index) {
    return CHANNEL_BANDWIDTH_MHZ[index];
}

static bool enqueue(int index, const ProtoFrame *frame, const char *label,
                     bool set_output, bool output_value,
                     bool set_level, int level_value,
                     bool set_mode, uint8_t mode_value) {
    int tail;
    SendRequest *req;

    if (g_queue_len >= QUEUE_CAP) {
        return false; /* queue exhausted - shouldn't happen at 16 channels in practice */
    }
    tail = (g_queue_head + g_queue_len) % QUEUE_CAP;
    req = &g_queue[tail];
    req->channel_index = index;
    req->frame = *frame;
    lstrcpynA(req->label, label, (int)sizeof(req->label));
    req->set_output = set_output;
    req->output_value = output_value;
    req->set_level = set_level;
    req->level_value = level_value;
    req->set_mode = set_mode;
    req->mode_value = mode_value;
    req->set_band = false;
    req->band_value = BAND_FULL;
    g_queue_len++;

    g_channels[index].busy = true;
    return true;
}

/* The request enqueue() just added - only valid right after it returned true. */
static SendRequest *last_enqueued(void) {
    return &g_queue[(g_queue_head + g_queue_len - 1) % QUEUE_CAP];
}

void channel_turn_output_on(int index) {
    ProtoFrame frame;
    ChannelState *ch = &g_channels[index];
    if (g_last_queued_output[index] == 1 && g_last_queued_level[index] == ch->last_level) {
        return; /* already the last thing queued for this channel */
    }
    proto_build_output_switch(&frame, ch->address, true);
    enqueue(index, &frame, "Output ON", true, true, true, ch->last_level, false, 0);
    g_last_queued_output[index] = 1;
    g_last_queued_level[index] = ch->last_level;
}

void channel_turn_output_off(int index) {
    ProtoFrame frame;
    ChannelState *ch = &g_channels[index];
    if (g_last_queued_output[index] == 0) {
        return; /* already the last thing queued for this channel */
    }
    proto_build_output_switch(&frame, ch->address, false);
    enqueue(index, &frame, "Output OFF", true, false, true, LEVEL_OFF, false, 0);
    g_last_queued_output[index] = 0;
    g_last_queued_level[index] = LEVEL_OFF;
}

void channel_set_level(int index, int level) {
    ChannelState *ch = &g_channels[index];
    int power_db;
    int power_code;
    ProtoFrame frame;
    char label[48];

    if (level == LEVEL_OFF) {
        channel_turn_output_off(index);
        return;
    }

    /* UL/DL are fixed at High (ECM locks the power ladder on them) -
     * the card's gauge and Bulk Actions' levels skip these channels too;
     * this just makes sure nothing else can slip a lower level through. */
    if (channel_effective_band(index) != BAND_FULL) {
        level = LEVEL_HIGH;
    }
    if (g_last_queued_output[index] == 1 && g_last_queued_level[index] == level) {
        return; /* already the last thing queued - see g_last_queued_output's
                  * comment: without this, dragging the gauge re-enqueues the
                  * exact same command on every WM_MOUSEMOVE tick. */
    }

    power_db = channel_level_power_db(level);
    power_code = proto_power_code(power_db);
    (void)power_code; /* proto_build_signal_control re-derives this itself */

    if (g_last_queued_output[index] != 1) {
        /* Signal Control alone doesn't re-enable RF output on this
         * hardware (confirmed in the reference app) - queue an explicit
         * Output ON first, same bus, same order. */
        ProtoFrame on_frame;
        proto_build_output_switch(&on_frame, ch->address, true);
        enqueue(index, &on_frame, "Output ON (resume)", true, true, false, 0, false, 0);
        g_last_queued_output[index] = 1;
    }

    proto_build_signal_control(&frame, ch->address, channel_effective_mode(index),
                                (uint16_t)channel_band_freq_mhz(index, channel_effective_band(index)),
                                (uint16_t)channel_band_bandwidth_mhz(index, channel_effective_band(index)), power_db);
    wsprintfA(label, "Level -> %d", level);
    enqueue(index, &frame, label, true, true, true, level, false, 0);
    ch->last_level = level;
    g_last_queued_level[index] = level;
}

void channel_set_mode(int index, uint8_t mode) {
    ChannelState *ch = &g_channels[index];
    /* The level this channel will be at once its queue drains (a level
     * change still waiting to go out included), not ch->level, which
     * only updates after a send settles - same reasoning as
     * channel_effective_mode(). */
    int level = (g_last_queued_level[index] > LEVEL_OFF) ? g_last_queued_level[index]
              : (ch->level != LEVEL_OFF) ? ch->level : ch->last_level;
    int power_db = channel_level_power_db(level);
    ProtoFrame frame;
    char label[48];

    uint8_t band = channel_effective_band(index);
    bool drop_band = false;

    if (mode >= PROTO_MODE_COUNT) {
        return;
    }
    /* ECM only runs UL/DL with the PRN modes - CW goes back to the full
     * band, in this same frame. */
    if (mode == PROTO_MODE_SINGLE && band != BAND_FULL) {
        band = BAND_FULL;
        drop_band = true;
    }
    proto_build_signal_control(&frame, ch->address, mode,
                                (uint16_t)channel_band_freq_mhz(index, band),
                                (uint16_t)channel_band_bandwidth_mhz(index, band), power_db);
    wsprintfA(label, "Mode -> %s (%s)", proto_mode_label(mode), proto_mode_name(mode));
    if (!enqueue(index, &frame, label, false, false, false, 0, true, mode)) {
        return;
    }
    if (drop_band) {
        SendRequest *req = last_enqueued();
        req->set_band = true;
        req->band_value = BAND_FULL;
        g_last_queued_band[index] = BAND_FULL;
    }
    g_last_queued_mode[index] = mode;
}

bool channel_has_split_bands(int index) {
    return index >= 0 && index < MAX_CHANNELS && SPLIT_BAND_MHZ[index][0][0] != 0;
}

const char *channel_band_label(int index, int band) {
    if (band == BAND_UL) return index == TDD_BAND_INDEX ? "T1" : "UL";
    if (band == BAND_DL) return index == TDD_BAND_INDEX ? "T2" : "DL";
    return "FL";
}

const char *channel_band_long_name(int index, int band) {
    if (band == BAND_UL) return index == TDD_BAND_INDEX ? "T1" : "Uplink";
    if (band == BAND_DL) return index == TDD_BAND_INDEX ? "T2" : "Downlink";
    return "Full";
}

int channel_band_freq_mhz(int index, int band) {
    if ((band == BAND_UL || band == BAND_DL) && channel_has_split_bands(index)) {
        return SPLIT_BAND_MHZ[index][band - 1][0];
    }
    return channel_freq_mhz(index);
}

int channel_band_bandwidth_mhz(int index, int band) {
    if ((band == BAND_UL || band == BAND_DL) && channel_has_split_bands(index)) {
        return SPLIT_BAND_MHZ[index][band - 1][1];
    }
    return channel_bandwidth_mhz(index);
}

uint8_t channel_effective_band(int index) {
    if (g_last_queued_band[index] >= 0) {
        return (uint8_t)g_last_queued_band[index];
    }
    return g_channels[index].band;
}

bool channel_effective_output_on(int index) {
    if (g_last_queued_output[index] >= 0) {
        return g_last_queued_output[index] == 1;
    }
    return g_channels[index].output_on;
}

int channel_effective_level(int index) {
    if (!channel_effective_output_on(index)) {
        return LEVEL_OFF;
    }
    if (g_last_queued_level[index] > LEVEL_OFF) {
        return g_last_queued_level[index];
    }
    return g_channels[index].output_on ? g_channels[index].level : g_channels[index].last_level;
}

bool channel_set_band(int index, uint8_t band) {
    ChannelState *ch = &g_channels[index];
    ProtoFrame frame;
    char label[48];
    int level;
    uint8_t mode = channel_effective_mode(index);
    bool queued;

    if (band > BAND_DL || band == channel_effective_band(index)) {
        return false;
    }
    if (band != BAND_FULL &&
        (!channel_has_split_bands(index) || !channel_effective_output_on(index) || mode == PROTO_MODE_SINGLE)) {
        return false;
    }
    /* UL/DL run at High (ECM's frames always carry power 00); FL keeps
     * whatever level the channel is at. */
    if (band != BAND_FULL) {
        level = LEVEL_HIGH;
    } else {
        level = (g_last_queued_level[index] > LEVEL_OFF) ? g_last_queued_level[index]
              : (ch->level != LEVEL_OFF) ? ch->level : ch->last_level;
    }
    proto_build_signal_control(&frame, ch->address, mode,
                                (uint16_t)channel_band_freq_mhz(index, band),
                                (uint16_t)channel_band_bandwidth_mhz(index, band),
                                channel_level_power_db(level));
    wsprintfA(label, "Band -> %s (%d MHz)", channel_band_long_name(index, band), channel_band_freq_mhz(index, band));
    queued = (band != BAND_FULL)
        ? enqueue(index, &frame, label, false, false, true, LEVEL_HIGH, false, 0)
        : enqueue(index, &frame, label, false, false, false, 0, false, 0);
    if (!queued) {
        return false;
    }
    last_enqueued()->set_band = true;
    last_enqueued()->band_value = band;
    g_last_queued_band[index] = band;
    if (band != BAND_FULL) {
        ch->last_level = LEVEL_HIGH;
        g_last_queued_level[index] = LEVEL_HIGH;
    }
    return true;
}

void channels_poll(void) {
    if (g_inflight) {
        if ((int32_t)(GetTickCount() - g_settle_deadline) >= 0) {
            ChannelState *ch = &g_channels[g_inflight_req.channel_index];
            if (g_inflight_req.set_output) {
                ch->output_on = g_inflight_req.output_value;
            }
            if (g_inflight_req.set_level) {
                ch->level = g_inflight_req.level_value;
            }
            if (g_inflight_req.set_mode) {
                ch->mode = g_inflight_req.mode_value;
            }
            if (g_inflight_req.set_band) {
                ch->band = g_inflight_req.band_value;
            }
            ch->busy = false;
            ch->unconfirmed = true;
            lstrcpynA(ch->last_command, g_inflight_req.label, (int)sizeof(ch->last_command));
            g_inflight = false;
        }
        return;
    }

    if (g_queue_len > 0) {
        SendRequest *req = &g_queue[g_queue_head];
        conn_send(g_conn, req->frame.data, req->frame.len);
        if (g_tx_hook) {
            g_tx_hook(req->channel_index, g_conn->last_send_code);
        }
        g_inflight_req = *req;
        g_inflight = true;
        g_settle_deadline = GetTickCount() + CHANNEL_SEND_SETTLE_MS;
        g_queue_head = (g_queue_head + 1) % QUEUE_CAP;
        g_queue_len--;
    }
}

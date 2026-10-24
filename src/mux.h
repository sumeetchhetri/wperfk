#ifndef MUX_H
#define MUX_H

// Multiplexed protocols (HTTP/2, HTTP/3): the protocol glue reports each stream's end
// to the engine (wrk.c), which counts it like an HTTP/1.1 response.

#include <stdbool.h>
#include "wrk.h"

enum {
    MUX_DONE,      // complete response
    MUX_RESET,     // the server reset the stream (errors.reset)
    MUX_REFUSED,   // never processed (GOAWAY): not an error, sent again
    MUX_ERROR,     // anything else (errors.read)
};

void mux_stream_closed(connection *, stream *, int how);
void mux_goaway(connection *, bool error);

// HTTP/3: the QUIC handshake completed; the connection ended (how below);
// after packets or a timer, start what is due and write.
enum {
    MUX_LOST_CONNECT,   // handshake failed or timed out (errors.connect, retried)
    MUX_LOST_CLOSED,    // the server closed it cleanly: a reconnect if nothing was in flight
    MUX_LOST_ERROR,     // anything else (errors.read)
};
void mux_up(connection *);
void mux_lost(connection *, int how);
void mux_settle(connection *);

extern bool mux_want_headers;   // response() is defined: collect headers and trailers
extern bool mux_want_body;      // response() or --expect-body
extern uint64_t mux_slots;      // stream slots per connection (-p)

#endif /* MUX_H */

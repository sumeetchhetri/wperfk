#ifndef MUX_H
#define MUX_H

// Multiplexed protocols (HTTP/2): the protocol glue reports each stream's end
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

extern bool mux_want_headers;   // response() is defined: collect headers and trailers
extern bool mux_want_body;      // response() or --expect-body

#endif /* MUX_H */

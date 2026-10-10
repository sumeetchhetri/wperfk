#ifndef H2_H
#define H2_H

// HTTP/2 over nghttp2: one client session per connection, fed with
// h2_recv() and drained with h2_pull(); the engine does the socket I/O.

#include <stdint.h>
#include <sys/types.h>
#include "wrk.h"

void     h2_init(void);
int      h2_open(connection *);                    // session + SETTINGS; 0: ok
void     h2_free(connection *);                    // no callbacks
int64_t  h2_submit(connection *, stream *);        // stream id, < 0: error
int      h2_recv(connection *, const char *, size_t);   // 0: ok
ssize_t  h2_pull(connection *, const uint8_t **);  // bytes to send (0: none, < 0: error)
uint64_t h2_max_streams(connection *);             // the server's SETTINGS_MAX_CONCURRENT_STREAMS
int      h2_done(connection *);                    // session has nothing left to do

#endif /* H2_H */

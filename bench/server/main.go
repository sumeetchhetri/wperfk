// Fixed HTTP/1.1 server for bench/bench.py: keep-alive, a 13-byte body, no logging.
// Standard library only, so it builds anywhere Go does.
package main

import (
	"flag"
	"log"
	"net/http"
	"runtime"
	"strconv"
)

func main() {
	addr := flag.String("addr", "127.0.0.1:8080", "listen address")
	procs := flag.Int("procs", runtime.NumCPU(), "GOMAXPROCS")
	flag.Parse()
	runtime.GOMAXPROCS(*procs)

	body := []byte("Hello, World!")
	length := strconv.Itoa(len(body))
	http.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		h := w.Header()
		h["Content-Type"] = []string{"text/plain"}
		h["Content-Length"] = []string{length}
		w.Write(body)
	})
	srv := &http.Server{Addr: *addr, MaxHeaderBytes: 1 << 16}
	log.Fatal(srv.ListenAndServe())
}

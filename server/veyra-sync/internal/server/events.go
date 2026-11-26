package server

import (
	"encoding/json"
	"fmt"
	"net/http"
	"sync"
	"time"
)

// event is one SSE message (SYNC_PROTOCOL §10). Data is JSON with collection names and sequence numbers
// only, never record data.
type event struct {
	name string
	data any
}

type subscriber struct {
	deviceID string
	ch       chan event
	closed   chan struct{}
	once     sync.Once
}

func (s *subscriber) close() { s.once.Do(func() { close(s.closed) }) }

// hub fans events out to the open streams of an account.
type hub struct {
	mu   sync.Mutex
	subs map[string]map[*subscriber]struct{} // account → streams
}

func newHub() *hub { return &hub{subs: map[string]map[*subscriber]struct{}{}} }

func (h *hub) subscribe(accountID, deviceID string, maxPerDevice int) (*subscriber, bool) {
	h.mu.Lock()
	defer h.mu.Unlock()
	n := 0
	for s := range h.subs[accountID] {
		if s.deviceID == deviceID {
			n++
		}
	}
	if n >= maxPerDevice {
		return nil, false
	}
	s := &subscriber{deviceID: deviceID, ch: make(chan event, 64), closed: make(chan struct{})}
	if h.subs[accountID] == nil {
		h.subs[accountID] = map[*subscriber]struct{}{}
	}
	h.subs[accountID][s] = struct{}{}
	return s, true
}

func (h *hub) unsubscribe(accountID string, s *subscriber) {
	h.mu.Lock()
	defer h.mu.Unlock()
	delete(h.subs[accountID], s)
	if len(h.subs[accountID]) == 0 {
		delete(h.subs, accountID)
	}
	s.close()
}

// publish sends an event to every stream of the account. A stream that cannot keep up is closed; its
// client reconnects and catches up from the hello event.
func (h *hub) publish(accountID string, ev event) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for s := range h.subs[accountID] {
		select {
		case s.ch <- ev:
		default:
			s.close()
		}
	}
}

// publishDevice sends an event to the streams of one device.
func (h *hub) publishDevice(accountID, deviceID string, ev event) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for s := range h.subs[accountID] {
		if s.deviceID == deviceID {
			select {
			case s.ch <- ev:
			default:
				s.close()
			}
		}
	}
}

// closeDevice ends every stream of a device (revocation).
func (h *hub) closeDevice(accountID, deviceID string) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for s := range h.subs[accountID] {
		if s.deviceID == deviceID {
			select {
			case s.ch <- event{name: "revoked", data: map[string]string{}}:
			default:
			}
			s.close()
		}
	}
}

// closeAccount ends every stream of an account (account deleted).
func (h *hub) closeAccount(accountID string) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for s := range h.subs[accountID] {
		select {
		case s.ch <- event{name: "revoked", data: map[string]string{}}:
		default:
		}
		s.close()
	}
}

func (h *hub) count() int {
	h.mu.Lock()
	defer h.mu.Unlock()
	n := 0
	for _, m := range h.subs {
		n += len(m)
	}
	return n
}

// handleEvents serves GET /v1/events (text/event-stream).
func (s *Server) handleEvents(w http.ResponseWriter, r *http.Request) {
	a := authFrom(r)
	flusher, ok := w.(http.Flusher)
	if !ok {
		writeErr(w, r, errInternal)
		return
	}
	sub, ok := s.hub.subscribe(a.accountID, a.deviceID, s.cfg.StreamsPerDevice)
	if !ok {
		writeErr(w, r, &apiError{status: http.StatusTooManyRequests, code: "rate_limited", msg: "too many event streams for this device", retryAfter: 30})
		return
	}
	defer s.hub.unsubscribe(a.accountID, sub)

	colls, err := s.store.Collections(r.Context(), a.accountID)
	if err != nil {
		writeErr(w, r, errInternal)
		return
	}
	heads := map[string]uint64{}
	for _, c := range colls {
		heads[c.Name] = c.Seq
	}
	rc := http.NewResponseController(w)
	// The stream outlives http.Server.ReadTimeout (TestEventStreamOutlivesReadTimeout); clear the read
	// deadline explicitly rather than rely on net/http internals.
	_ = rc.SetReadDeadline(time.Time{})
	h := w.Header()
	h.Set("Content-Type", "text/event-stream")
	h.Set("Cache-Control", "no-store")
	h.Set("X-Accel-Buffering", "no")
	w.WriteHeader(http.StatusOK)

	write := func(ev event) bool {
		_ = rc.SetWriteDeadline(time.Now().Add(30 * time.Second))
		var err error
		if ev.name == "" {
			_, err = fmt.Fprint(w, ": ping\n\n")
		} else {
			b, _ := json.Marshal(ev.data)
			_, err = fmt.Fprintf(w, "event: %s\ndata: %s\n\n", ev.name, b)
		}
		if err != nil {
			return false
		}
		flusher.Flush()
		return true
	}
	if !write(event{name: "hello", data: map[string]any{"collections": heads}}) {
		return
	}
	ping := time.NewTicker(s.cfg.PingInterval)
	defer ping.Stop()
	// The stream ends with the token (the client reconnects with a fresh one).
	expiry := time.NewTimer(time.Until(time.UnixMilli(a.tokenExpiresMs)))
	defer expiry.Stop()
	for {
		select {
		case <-r.Context().Done():
			return
		case <-sub.closed:
			// Drain a pending "revoked" so the client learns why.
			for {
				select {
				case ev := <-sub.ch:
					if ev.name == "revoked" {
						write(ev)
						return
					}
				default:
					return
				}
			}
		case <-s.shutdown:
			return
		case <-expiry.C:
			return
		case ev := <-sub.ch:
			if !write(ev) {
				return
			}
			if ev.name == "revoked" {
				return
			}
		case <-ping.C:
			// Revocations from the admin CLI (another process) are seen here at the latest.
			d, err := s.store.GetDevice(r.Context(), a.deviceID)
			if err != nil || d.Revoked() {
				write(event{name: "revoked", data: map[string]string{}})
				return
			}
			if !write(event{}) {
				return
			}
		}
	}
}

package syncclient

import (
	"bufio"
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"strings"
)

// Event is one Server-Sent Event of /v1/events (§10).
type Event struct {
	Name string
	Data map[string]any
}

// Events opens the event stream. The channel closes when the stream ends (token expiry, revocation,
// server shutdown, ctx). The real client reconnects with backoff and polls meanwhile.
func (c *Client) Events(ctx context.Context) (<-chan Event, error) {
	tok, err := c.Token(ctx)
	if err != nil {
		return nil, err
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, strings.TrimRight(c.BaseURL, "/")+"/v1/events", nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Authorization", "Bearer "+tok)
	req.Header.Set("Accept", "text/event-stream")
	req.Header.Set("Veyra-Sync-Protocol", "1")
	hc := &http.Client{} // no timeout: long-lived stream
	resp, err := hc.Do(req)
	if err != nil {
		return nil, err
	}
	if resp.StatusCode != http.StatusOK {
		resp.Body.Close()
		return nil, fmt.Errorf("events: %s", resp.Status)
	}
	ch := make(chan Event, 16)
	go func() {
		defer close(ch)
		defer resp.Body.Close()
		sc := bufio.NewScanner(resp.Body)
		var name, data string
		for sc.Scan() {
			line := sc.Text()
			switch {
			case line == "":
				if name != "" {
					ev := Event{Name: name, Data: map[string]any{}}
					_ = json.Unmarshal([]byte(data), &ev.Data)
					select {
					case ch <- ev:
					case <-ctx.Done():
						return
					}
				}
				name, data = "", ""
			case strings.HasPrefix(line, "event: "):
				name = line[len("event: "):]
			case strings.HasPrefix(line, "data: "):
				data += line[len("data: "):]
			}
		}
	}()
	return ch, nil
}

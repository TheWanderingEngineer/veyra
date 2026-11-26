package server

import (
	"math"
	"sync"
	"time"
)

// bucketLimiter is a keyed token bucket (SRV-013). Keys are device IDs or client addresses; nothing
// here is persisted or logged.
type bucketLimiter struct {
	mu     sync.Mutex
	rate   float64 // tokens per second
	burst  float64
	now    func() time.Time
	bucket map[string]*bucket
}

type bucket struct {
	tokens float64
	last   time.Time
}

func newBucketLimiter(perSecond float64, burst int, now func() time.Time) *bucketLimiter {
	return &bucketLimiter{rate: perSecond, burst: float64(burst), now: now, bucket: map[string]*bucket{}}
}

// allow takes one token; if none is left it returns false and the seconds until one is available.
func (l *bucketLimiter) allow(key string) (bool, int) {
	l.mu.Lock()
	defer l.mu.Unlock()
	now := l.now()
	b := l.bucket[key]
	if b == nil {
		b = &bucket{tokens: l.burst, last: now}
		l.bucket[key] = b
	}
	b.tokens = math.Min(l.burst, b.tokens+now.Sub(b.last).Seconds()*l.rate)
	b.last = now
	if b.tokens >= 1 {
		b.tokens--
		return true, 0
	}
	return false, int(math.Ceil((1 - b.tokens) / l.rate))
}

// prune forgets full buckets (idle keys).
func (l *bucketLimiter) prune() {
	l.mu.Lock()
	defer l.mu.Unlock()
	now := l.now()
	for k, b := range l.bucket {
		if b.tokens+now.Sub(b.last).Seconds()*l.rate >= l.burst {
			delete(l.bucket, k)
		}
	}
}

// lockout counts consecutive failures per key: after `free` failures each further failure locks the key
// for 2, 4, 8 … seconds, at most max (SRV-013 "failed-auth lockout with backoff").
type lockout struct {
	mu   sync.Mutex
	free int
	max  time.Duration
	now  func() time.Time
	m    map[string]*lockState
}

type lockState struct {
	failures int
	until    time.Time
	last     time.Time
}

func newLockout(free int, max time.Duration, now func() time.Time) *lockout {
	return &lockout{free: free, max: max, now: now, m: map[string]*lockState{}}
}

// locked reports whether key is locked and for how many seconds.
func (l *lockout) locked(key string) (bool, int) {
	l.mu.Lock()
	defer l.mu.Unlock()
	s := l.m[key]
	if s == nil {
		return false, 0
	}
	if d := s.until.Sub(l.now()); d > 0 {
		return true, int(math.Ceil(d.Seconds()))
	}
	return false, 0
}

func (l *lockout) fail(key string) {
	l.mu.Lock()
	defer l.mu.Unlock()
	now := l.now()
	s := l.m[key]
	if s == nil {
		s = &lockState{}
		l.m[key] = s
	}
	s.failures++
	s.last = now
	if over := s.failures - l.free; over > 0 {
		d := time.Duration(1<<min(over, 20)) * time.Second
		if d > l.max {
			d = l.max
		}
		s.until = now.Add(d)
	}
}

func (l *lockout) success(key string) {
	l.mu.Lock()
	delete(l.m, key)
	l.mu.Unlock()
}

// prune forgets keys without failures in the last day.
func (l *lockout) prune() {
	l.mu.Lock()
	defer l.mu.Unlock()
	cut := l.now().Add(-24 * time.Hour)
	for k, s := range l.m {
		if s.last.Before(cut) && s.until.Before(l.now()) {
			delete(l.m, k)
		}
	}
}

// windowCounter allows n events per window per key (pairing joins with unknown codes).
type windowCounter struct {
	mu     sync.Mutex
	n      int
	window time.Duration
	now    func() time.Time
	m      map[string][]time.Time
}

func newWindowCounter(n int, window time.Duration, now func() time.Time) *windowCounter {
	return &windowCounter{n: n, window: window, now: now, m: map[string][]time.Time{}}
}

// exceeded reports whether key already had n events in the window.
func (c *windowCounter) exceeded(key string) (bool, int) {
	c.mu.Lock()
	defer c.mu.Unlock()
	c.trim(key)
	ts := c.m[key]
	if len(ts) >= c.n {
		return true, int(math.Ceil(ts[0].Add(c.window).Sub(c.now()).Seconds()))
	}
	return false, 0
}

func (c *windowCounter) add(key string) {
	c.mu.Lock()
	defer c.mu.Unlock()
	c.trim(key)
	c.m[key] = append(c.m[key], c.now())
}

// reset forgets the events of key (a successful sign-in clears the username's failures).
func (c *windowCounter) reset(key string) {
	c.mu.Lock()
	delete(c.m, key)
	c.mu.Unlock()
}

func (c *windowCounter) trim(key string) {
	cut := c.now().Add(-c.window)
	ts := c.m[key]
	i := 0
	for i < len(ts) && ts[i].Before(cut) {
		i++
	}
	if i == len(ts) {
		delete(c.m, key)
	} else {
		c.m[key] = ts[i:]
	}
}

func (c *windowCounter) prune() {
	c.mu.Lock()
	defer c.mu.Unlock()
	for k := range c.m {
		c.trim(k)
	}
}

package server

import (
	"testing"
	"time"
)

type tclock struct{ t time.Time }

func (c *tclock) now() time.Time { return c.t }

func TestBucketLimiter(t *testing.T) {
	c := &tclock{t: time.Unix(0, 0)}
	l := newBucketLimiter(1, 3, c.now)
	for i := 0; i < 3; i++ {
		if ok, _ := l.allow("k"); !ok {
			t.Fatalf("burst %d refused", i)
		}
	}
	if ok, retry := l.allow("k"); ok || retry != 1 {
		t.Fatalf("over burst: %v %d", ok, retry)
	}
	if ok, _ := l.allow("other"); !ok {
		t.Fatal("keys are independent")
	}
	c.t = c.t.Add(time.Second)
	if ok, _ := l.allow("k"); !ok {
		t.Fatal("refill")
	}
	c.t = c.t.Add(time.Hour)
	l.prune()
	if len(l.bucket) != 0 {
		t.Fatal("prune")
	}
}

func TestLockoutBackoff(t *testing.T) {
	c := &tclock{t: time.Unix(0, 0)}
	l := newLockout(5, 15*time.Minute, c.now)
	for i := 0; i < 5; i++ {
		l.fail("k")
	}
	if locked, _ := l.locked("k"); locked {
		t.Fatal("locked within free failures")
	}
	l.fail("k")
	if locked, s := l.locked("k"); !locked || s != 2 {
		t.Fatalf("first lock %v %d", locked, s)
	}
	l.fail("k")
	if _, s := l.locked("k"); s != 4 {
		t.Fatalf("second lock %d", s)
	}
	for i := 0; i < 30; i++ {
		l.fail("k")
	}
	if _, s := l.locked("k"); s != 900 {
		t.Fatalf("capped lock %d", s)
	}
	l.success("k")
	if locked, _ := l.locked("k"); locked {
		t.Fatal("success clears")
	}
}

func TestWindowCounter(t *testing.T) {
	c := &tclock{t: time.Unix(0, 0)}
	w := newWindowCounter(2, time.Minute, c.now)
	w.add("a")
	w.add("a")
	if ex, _ := w.exceeded("a"); !ex {
		t.Fatal("not exceeded")
	}
	c.t = c.t.Add(61 * time.Second)
	if ex, _ := w.exceeded("a"); ex {
		t.Fatal("window did not slide")
	}
}

func TestPairingCodes(t *testing.T) {
	seen := map[string]bool{}
	for i := 0; i < 1000; i++ {
		c := newCode()
		if len(c) != 8 || seen[c] {
			t.Fatalf("code %q", c)
		}
		seen[c] = true
		if normalizeCode(c[:4]+"-"+c[4:]) != c {
			t.Fatal("normalize")
		}
	}
	if normalizeCode("ab1o-ilxx") != "AB1011XX" {
		t.Fatal(normalizeCode("ab1o-ilxx"))
	}
}

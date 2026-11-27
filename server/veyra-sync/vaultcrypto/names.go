package vaultcrypto

import (
	"encoding/base64"
	"errors"
	"strings"
	"time"
	"unicode/utf8"

	"golang.org/x/crypto/blake2b"
	"golang.org/x/text/unicode/norm"
)

// Fold is the name comparison form for name tags (§3.2): ASCII-lowercase(NFC(name)); only A-Z change.
func Fold(name string) string {
	n := norm.NFC.String(name)
	b := []byte(n)
	for i, c := range b {
		if c >= 'A' && c <= 'Z' {
			b[i] = c + ('a' - 'A')
		}
	}
	return string(b)
}

// NameTag = b64u(BLAKE2b-128(key = tag_key, "veyra-vault/v1/name-tag" || lp(parent_id) || lp(fold(name)))).
func NameTag(tagKey []byte, parentID, name string) string {
	h, err := blake2b.New(16, tagKey)
	if err != nil {
		panic(err)
	}
	h.Write([]byte(LabelNameTag))
	h.Write(lp(parentID))
	h.Write(lp(Fold(name)))
	return base64.RawURLEncoding.EncodeToString(h.Sum(nil))
}

// splitExt splits a name into stem and extension (without the dot): the extension is the part after
// the last '.' when it is 1-10 characters and the name does not start with that dot (§3.3).
func splitExt(name string) (stem, ext string) {
	i := strings.LastIndexByte(name, '.')
	if i <= 0 {
		return name, ""
	}
	e := name[i+1:]
	if n := utf8.RuneCountInString(e); n < 1 || n > 10 {
		return name, ""
	}
	return name[:i], e
}

func joinExt(stem, ext string) string {
	if ext == "" {
		return stem
	}
	return stem + "." + ext
}

// KeepBothName is "stem (n).ext" (n >= 2): the n-th "keep both" candidate for name (§3.3).
func KeepBothName(name string, n int) string {
	stem, ext := splitExt(name)
	return joinExt(stem+" ("+itoa(n)+")", ext)
}

// ConflictName is "stem (conflict from <device> <YYYY-MM-DD HH-MM>).ext" with the device name cut to 40
// characters and the writing device's local time (§3.3).
func ConflictName(name, device string, local time.Time) string {
	if utf8.RuneCountInString(device) > 40 {
		device = string([]rune(device)[:40])
	}
	stem, ext := splitExt(name)
	return joinExt(stem+" (conflict from "+device+" "+local.Format("2006-01-02 15-04")+")", ext)
}

func itoa(n int) string {
	if n == 0 {
		return "0"
	}
	neg := n < 0
	if neg {
		n = -n
	}
	var b [20]byte
	i := len(b)
	for n > 0 {
		i--
		b[i] = byte('0' + n%10)
		n /= 10
	}
	if neg {
		i--
		b[i] = '-'
	}
	return string(b[i:])
}

var reserved = map[string]bool{"con": true, "prn": true, "aux": true, "nul": true}

func init() {
	for i := 1; i <= 9; i++ {
		reserved["com"+itoa(i)] = true
		reserved["lpt"+itoa(i)] = true
	}
}

// ErrName is returned by ValidName with the reason in its text.
var ErrName = errors.New("invalid name")

type nameError string

func (e nameError) Error() string   { return "invalid name: " + string(e) }
func (e nameError) Is(t error) bool { return t == ErrName }

// ValidName checks the client name rule of §3.1 on the NFC form of name.
func ValidName(name string) error {
	if !utf8.ValidString(name) {
		return nameError("not UTF-8")
	}
	n := norm.NFC.String(name)
	if len(n) < 1 || len(n) > 255 {
		return nameError("must be 1 to 255 bytes")
	}
	for _, r := range n {
		if r < 0x20 || r == 0x7f {
			return nameError("control character")
		}
		if strings.ContainsRune(`/\:*?"<>|`, r) {
			return nameError("forbidden character " + string(r))
		}
	}
	if n == "." || n == ".." {
		return nameError("reserved")
	}
	if n[0] == ' ' || n[len(n)-1] == ' ' {
		return nameError("leading or trailing space")
	}
	if strings.HasSuffix(n, ".") {
		return nameError("ends with a dot")
	}
	base := strings.ToLower(n)
	if i := strings.IndexByte(base, '.'); i >= 0 {
		base = base[:i]
	}
	if reserved[base] {
		return nameError("reserved Windows name")
	}
	return nil
}

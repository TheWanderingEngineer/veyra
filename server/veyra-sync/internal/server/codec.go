package server

import (
	"errors"
	"io"
	"mime"
	"net/http"
	"strconv"
	"strings"

	"google.golang.org/protobuf/encoding/protojson"
	"google.golang.org/protobuf/proto"

	pb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb"
)

const (
	ctProto = "application/x-protobuf"
	ctJSON  = "application/json"
)

// apiError is an error with an HTTP status and protocol error code (SYNC_PROTOCOL §11).
type apiError struct {
	status     int
	code       string
	msg        string
	retryAfter int
}

func (e *apiError) Error() string { return e.code + ": " + e.msg }

func errf(status int, code, msg string) *apiError {
	return &apiError{status: status, code: code, msg: msg}
}

var (
	errBadRequest   = func(msg string) *apiError { return errf(http.StatusBadRequest, "bad_request", msg) }
	errUnauthorized = errf(http.StatusUnauthorized, "unauthorized", "missing or unknown access token")
	errNotFound     = errf(http.StatusNotFound, "not_found", "not found")
	errInternal     = errf(http.StatusInternalServerError, "internal", "internal error")
)

func isJSON(ct string) bool {
	mt, _, err := mime.ParseMediaType(ct)
	return err == nil && (mt == ctJSON)
}

func isProto(ct string) bool {
	mt, _, err := mime.ParseMediaType(ct)
	return err == nil && (mt == ctProto || mt == "application/protobuf" || mt == "application/vnd.google.protobuf")
}

// responseType picks protobuf or JSON for the response: Accept first, then the request body type.
func responseType(r *http.Request) string {
	for _, part := range strings.Split(r.Header.Get("Accept"), ",") {
		p := strings.TrimSpace(part)
		if isJSON(p) {
			return ctJSON
		}
		if isProto(p) {
			return ctProto
		}
	}
	if isJSON(r.Header.Get("Content-Type")) {
		return ctJSON
	}
	return ctProto
}

var jsonOut = protojson.MarshalOptions{EmitUnpopulated: false, UseProtoNames: false}
var jsonIn = protojson.UnmarshalOptions{DiscardUnknown: true}

// decode reads a request body of at most limit bytes into m.
func decode(w http.ResponseWriter, r *http.Request, m proto.Message, limit int64) error {
	ct := r.Header.Get("Content-Type")
	body, err := io.ReadAll(http.MaxBytesReader(w, r.Body, limit))
	if err != nil {
		var mbe *http.MaxBytesError
		if errors.As(err, &mbe) {
			return errf(http.StatusRequestEntityTooLarge, "request_too_large", "request body too large")
		}
		return errBadRequest("cannot read body")
	}
	switch {
	case isJSON(ct):
		if err := jsonIn.Unmarshal(body, m); err != nil {
			return errBadRequest("invalid JSON message")
		}
	case isProto(ct) || (ct == "" && len(body) == 0):
		if err := proto.Unmarshal(body, m); err != nil {
			return errBadRequest("invalid protobuf message")
		}
	default:
		return errf(http.StatusUnsupportedMediaType, "unsupported_media_type", "use application/x-protobuf or application/json")
	}
	return nil
}

func writeMsg(w http.ResponseWriter, r *http.Request, status int, m proto.Message) {
	var b []byte
	var err error
	ct := responseType(r)
	if ct == ctJSON {
		b, err = jsonOut.Marshal(m)
	} else {
		b, err = proto.Marshal(m)
	}
	if err != nil {
		http.Error(w, "encoding error", http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", ct)
	w.Header().Set("Content-Length", strconv.Itoa(len(b)))
	w.WriteHeader(status)
	_, _ = w.Write(b)
}

func writeErr(w http.ResponseWriter, r *http.Request, err error) {
	var ae *apiError
	if !errors.As(err, &ae) {
		ae = errInternal
	}
	if ae.retryAfter > 0 {
		w.Header().Set("Retry-After", strconv.Itoa(ae.retryAfter))
	}
	writeMsg(w, r, ae.status, &pb.Error{Code: ae.code, Message: ae.msg, RetryAfterSeconds: uint32(ae.retryAfter)})
}

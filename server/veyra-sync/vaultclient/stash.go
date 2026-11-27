package vaultclient

import (
	"context"
	"fmt"
	"net/http"
	"time"

	vpb "github.com/TheWanderingEngineer/veyra/server/veyra-sync/syncpb/vaultpb"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/vaultcrypto"
)

func nowMs() int64 { return time.Now().UnixMilli() }

// SealStash seals a stash item meta for (item, version).
func (v *Client) SealStash(itemID string, version uint64, m *vpb.StashItemMeta) ([]byte, error) {
	return vaultcrypto.SealStashMeta(v.Keyring, m, v.S.AccountID, itemID, version, vaultcrypto.Auto, nil)
}

// OpenStash opens a stash item's meta (checking its content ID against the server's).
func (v *Client) OpenStash(it *vpb.StashItem) (*vpb.StashItemMeta, error) {
	m, err := vaultcrypto.OpenStashMeta(v.Keyring, it.Meta, v.S.AccountID, it.ItemId, it.Version)
	if err != nil {
		return nil, err
	}
	if m.GetContent().GetContentId() != it.ContentId || m.GetThumb().GetContent().GetContentId() != it.ThumbId {
		return nil, vaultcrypto.ErrIntegrity
	}
	return m, nil
}

// StashRequest builds a create request for a new item.
func (v *Client) StashRequest(m *vpb.StashItemMeta) (*vpb.CreateStashItemRequest, error) {
	id := vaultcrypto.NewID()
	if m.AddedBy == nil {
		m.AddedBy = v.device()
	}
	if m.CreatedMs == 0 {
		m.CreatedMs = nowMs()
	}
	env, err := v.SealStash(id, 1, m)
	if err != nil {
		return nil, err
	}
	return &vpb.CreateStashItemRequest{OpId: vaultcrypto.Random(16), ItemId: id, Meta: env, ContentId: m.GetContent().GetContentId(),
		ThumbId: m.GetThumb().GetContent().GetContentId()}, nil
}

// StashText stashes a text (or, with url, a link) item.
func (v *Client) StashText(ctx context.Context, text string) (*vpb.StashItem, error) {
	req, err := v.StashRequest(&vpb.StashItemMeta{Kind: vpb.StashItemMeta_TEXT, Text: text, Source: "type"})
	if err != nil {
		return nil, err
	}
	var it vpb.StashItem
	return &it, v.call(ctx, http.MethodPost, "/v1/stash/items", req, &it)
}

// StashFile uploads data into the Stash and creates the item in the commit.
func (v *Client) StashFile(ctx context.Context, name, mime string, data []byte) (*vpb.StashItem, *Upload, error) {
	u := NewUpload(vpb.Area_STASH, uint64(len(data)), mime)
	if err := v.Send(ctx, u, bytesReaderAt(data), 0); err != nil {
		return nil, u, err
	}
	ref, err := u.Ref()
	if err != nil {
		return nil, u, err
	}
	kind := vpb.StashItemMeta_FILE
	if len(mime) > 6 && mime[:6] == "image/" {
		kind = vpb.StashItemMeta_IMAGE
	}
	req, err := v.StashRequest(&vpb.StashItemMeta{Kind: kind, Name: name, Mime: mime, Size: uint64(len(data)), Content: ref, Source: "drop", ContentHash: u.ContentHash})
	if err != nil {
		return nil, u, err
	}
	res, err := v.Commit(ctx, u, nil, req)
	if err != nil {
		return nil, u, err
	}
	if res.StashError != "" {
		return nil, u, fmt.Errorf("stash item: %s", res.StashError)
	}
	return res.StashItem, u, nil
}

// DeleteStash deletes one item.
func (v *Client) DeleteStash(ctx context.Context, id string) (*vpb.StashItem, error) {
	var it vpb.StashItem
	return &it, v.call(ctx, http.MethodDelete, "/v1/stash/items/"+id, nil, &it)
}

// ClearStash deletes every item.
func (v *Client) ClearStash(ctx context.Context) (*vpb.ClearStashResponse, error) {
	var r vpb.ClearStashResponse
	return &r, v.call(ctx, http.MethodDelete, "/v1/stash/items", nil, &r)
}

// StashSettings is GET /v1/stash/settings.
func (v *Client) StashSettings(ctx context.Context) (*vpb.StashSettings, error) {
	var r vpb.StashSettings
	return &r, v.call(ctx, http.MethodGet, "/v1/stash/settings", nil, &r)
}

// SetStashTTL is PUT /v1/stash/settings.
func (v *Client) SetStashTTL(ctx context.Context, seconds uint32) (*vpb.StashSettings, error) {
	var r vpb.StashSettings
	return &r, v.call(ctx, http.MethodPut, "/v1/stash/settings", &vpb.PutStashSettingsRequest{TtlSeconds: seconds}, &r)
}

// StashChanges reads one page of the stash feed.
func (v *Client) StashChanges(ctx context.Context, since uint64) (*vpb.StashChanges, error) {
	var r vpb.StashChanges
	return &r, v.call(ctx, http.MethodGet, fmt.Sprintf("/v1/stash/changes?since=%d", since), nil, &r)
}

// MoveToVault turns a stash item into a Vault node in folder parent without uploading again (§9): same
// content, same FK; text becomes a note, links a link, images and files a file.
func (v *Client) MoveToVault(ctx context.Context, it *vpb.StashItem, parent string) (*vpb.NodeOpResult, error) {
	sm, err := v.OpenStash(it)
	if err != nil {
		return nil, err
	}
	m := &vpb.VaultNodeMeta{CreatedMs: nowMs(), ModifiedMs: nowMs(), Source: "stash", AddedBy: sm.AddedBy, OriginUrl: sm.OriginUrl}
	switch sm.Kind {
	case vpb.StashItemMeta_TEXT:
		title := sm.Text
		if r := []rune(title); len(r) > 60 {
			title = string(r[:60])
		}
		m.Kind, m.Name, m.Note = vpb.VaultNodeMeta_NOTE, title, &vpb.NoteBody{Text: sm.Text}
	case vpb.StashItemMeta_LINK:
		m.Kind, m.Name, m.Link = vpb.VaultNodeMeta_LINK, sm.Title, &vpb.LinkBody{Url: sm.Url, Title: sm.Title}
	default:
		m.Kind, m.Name, m.Mime, m.Size, m.Content, m.Thumb, m.ContentHash = vpb.VaultNodeMeta_FILE, sm.Name, sm.Mime, sm.Size, sm.Content, sm.Thumb, sm.ContentHash
	}
	nodeID := vaultcrypto.NewID()
	name := m.Name
	for k := 1; ; k++ {
		if k > 1 {
			m.Name = vaultcrypto.KeepBothName(name, k)
		}
		op, err := v.CreateOp(nodeID, parent, m)
		if err != nil {
			return nil, err
		}
		var r vpb.NodeOpResult
		if err := v.call(ctx, http.MethodPost, "/v1/stash/items/"+it.ItemId+"/to-vault", &vpb.StashToVaultRequest{Node: op}, &r); err != nil {
			return nil, err
		}
		if r.Status == vpb.NodeOpResult_CONFLICT && r.Error == "name_taken" && k < 99 {
			continue
		}
		return &r, nil
	}
}

type bytesReaderAt []byte

func (b bytesReaderAt) ReadAt(p []byte, off int64) (int, error) {
	if off >= int64(len(b)) {
		if len(p) == 0 {
			return 0, nil
		}
		return 0, fmt.Errorf("read past end")
	}
	n := copy(p, b[off:])
	if n < len(p) {
		return n, fmt.Errorf("short read")
	}
	return n, nil
}

// BytesSource adapts a byte slice for Send / UploadFile.
func BytesSource(b []byte) bytesReaderAt { return bytesReaderAt(b) }

package integration

import "github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"

func reopen(path string) (*store.Store, error) {
	return store.Open(path, store.Options{SkipSynchronousFull: true})
}

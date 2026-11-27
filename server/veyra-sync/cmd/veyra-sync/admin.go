package main

import (
	"context"
	"flag"
	"fmt"
	"os"
	"text/tabwriter"
	"time"

	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/server"
	"github.com/TheWanderingEngineer/veyra/server/veyra-sync/internal/store"
)

func ms(t int64) string {
	if t == 0 {
		return "-"
	}
	return time.UnixMilli(t).UTC().Format("2006-01-02 15:04 UTC")
}

func admin(s settings, args []string) error {
	if len(args) == 0 {
		usage()
		return fmt.Errorf("missing admin command")
	}
	ctx := context.Background()
	cmd, rest := args[0], args[1:]
	if cmd == "vault" {
		return adminVault(s, rest)
	}
	if cmd == "verify" && len(rest) == 1 {
		if err := store.VerifyFile(ctx, rest[0]); err != nil {
			return err
		}
		fmt.Println("ok:", rest[0])
		return nil
	}
	if cmd == "backups" {
		files, err := store.ListBackups(s.backupDir)
		if err != nil {
			return err
		}
		for _, f := range files {
			fi, _ := os.Stat(f)
			fmt.Printf("%s\t%d bytes\n", f, fi.Size())
		}
		return nil
	}
	if !fileExists(s.dbPath) {
		return fmt.Errorf("no database at %s", s.dbPath)
	}
	st, err := store.Open(s.dbPath, store.Options{})
	if err != nil {
		return err
	}
	defer st.Close()
	tw := tabwriter.NewWriter(os.Stdout, 0, 2, 2, ' ', 0)
	defer tw.Flush()

	switch cmd {
	case "setup-token":
		fs := flag.NewFlagSet("setup-token", flag.ContinueOnError)
		ttl := fs.Duration("ttl", 24*time.Hour, "validity")
		note := fs.String("note", "", "note for yourself (stored on the server)")
		if err := fs.Parse(rest); err != nil {
			return err
		}
		tok, exp, err := st.CreateSetupToken(ctx, *ttl, *note)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "setup token:\t%s\nvalid until:\t%s\nserver id:\t%s\n", tok, exp.UTC().Format(time.RFC3339), st.ServerID())
		fmt.Fprintln(tw, "Enter it in Veyra (Settings → Sync → Set up on this server). It creates one account and works once.")
	case "accounts":
		accs, err := st.Accounts(ctx)
		if err != nil {
			return err
		}
		fmt.Fprintln(tw, "ACCOUNT\tUSERNAME\tCREATED\tEPOCH\tDEVICES\tRECORDS\tBYTES")
		for _, a := range accs {
			u := a.Username
			if u == "" {
				u = "-"
			}
			fmt.Fprintf(tw, "%s\t%s\t%s\t%d\t%d\t%d\t%d\n", a.ID, u, ms(a.CreatedMs), a.Epoch, a.Devices, a.Records, a.Bytes)
		}
	case "devices":
		acc := ""
		if len(rest) > 0 {
			acc = rest[0]
		}
		ds, err := st.ListDevices(ctx, acc)
		if err != nil {
			return err
		}
		fmt.Fprintln(tw, "DEVICE\tACCOUNT\tNAME\tPLATFORM\tVIA\tCREATED\tLAST SEEN\tREVOKED")
		for _, d := range ds {
			fmt.Fprintf(tw, "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", d.ID, d.AccountID, d.Name, d.Platform, d.EnrolledVia, ms(d.CreatedMs), ms(d.LastSeenMs), ms(d.RevokedMs))
		}
	case "revoke":
		if len(rest) != 1 {
			return fmt.Errorf("usage: revoke <device-id>")
		}
		d, err := st.RevokeDevice(ctx, "", rest[0])
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "revoked %s (%s); its open event streams end within %s\n", d.ID, d.Name, server.Defaults().PingInterval)
	case "delete-account":
		if len(rest) != 1 {
			return fmt.Errorf("usage: delete-account <username|account-id>")
		}
		id, err := st.FindAccount(ctx, rest[0])
		if err != nil {
			return fmt.Errorf("%s: %w", rest[0], err)
		}
		if err := st.DeleteAccount(ctx, id); err != nil {
			return err
		}
		deleteVaultAccount(ctx, id)
		fmt.Fprintf(tw, "deleted account %s (%s); its event streams end within %s\n", id, rest[0], server.Defaults().PingInterval)
	case "stats":
		x, err := st.Stats(ctx)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "schema\t%d\naccounts\t%d\ndevices\t%d (+%d revoked)\nrecords\t%d (%d tombstones)\npayload bytes\t%d\ndatabase file\t%d bytes (+%d WAL)\nserver id\t%s\n",
			x.SchemaVersion, x.Accounts, x.Devices, x.RevokedDevices, x.Records, x.Tombstones, x.PayloadBytes, x.FileBytes, x.WALBytes, st.ServerID())
	case "compact":
		c := server.Defaults()
		x, err := st.Compact(ctx, c.TombstoneRetention, c.OpRetention)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "removed: %d expired records/tombstones, %d op ids, %d tokens, %d setup tokens\n", x.Tombstones, x.Ops, x.Tokens, x.SetupTokens)
	case "vacuum":
		before, _ := st.Stats(ctx)
		if err := st.Vacuum(ctx); err != nil {
			return err
		}
		after, _ := st.Stats(ctx)
		fmt.Fprintf(tw, "database file %d → %d bytes\n", before.FileBytes, after.FileBytes)
	case "backup":
		fs := flag.NewFlagSet("backup", flag.ContinueOnError)
		dir := fs.String("dir", s.backupDir, "target directory")
		if err := fs.Parse(rest); err != nil {
			return err
		}
		p, err := st.Backup(ctx, *dir, s.backupKeep)
		if err != nil {
			return err
		}
		fmt.Fprintf(tw, "backup written and verified: %s\n", p)
	case "verify":
		if err := st.Verify(ctx); err != nil {
			return err
		}
		fmt.Fprintf(tw, "ok: %s\n", s.dbPath)
	default:
		usage()
		return fmt.Errorf("unknown admin command %q", cmd)
	}
	return nil
}

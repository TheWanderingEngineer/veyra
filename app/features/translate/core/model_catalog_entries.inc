// The on-device translation files of this build (model_catalog.h). Source: Mozilla's Remote Settings
// (https://firefox.settings.services.mozilla.com/v1/buckets/main/collections/translations-models/records and
// .../translations-wasm/records), attachments from https://firefox-settings-attachments.cdn.mozilla.net/ with the
// SHA-256 Mozilla publishes; licence MPL-2.0 (models: mozilla/translations README; engine: moz.yaml of
// toolkit/components/translations/bergamot-translator). Copied to the update feed with
// tools/release/publish_translation_models.ps1, which reads the "FILE" lines below.
//
// Use a new file name whenever a file's bytes change (the version is part of the name): installs that already
// downloaded the old file fetch the new one, and the old file is cleaned from their folder once it is no longer
// listed. Publish the files first, then ship the build that lists them.
//
// ENGINE: bergamot-translator v0.6.0 (Firefox translations-wasm record 3.0, revision 1de4a085d3a7, fx 141).
// It must match the glue ui/public/translate-engine/bergamot-translator.js (same release).
#define VEYRA_TRANSLATE_ENGINE_VERSION "0.6.0"
#define VEYRA_TRANSLATE_ENGINE \
  /* FILE */ {"bergamot-translator-v0.6.0.wasm", 4960506, "a3a89d9ad0a4ed8f27bf3e403701b23f5709816f6376438503f2fa5b0182c2dc", "engine"}
// PAIRS: Mozilla's released base-memory models v2.2 (flores200-plus COMET22: ar->en 0.860, en->ar 0.860).
#define VEYRA_TRANSLATE_PAIRS \
  {"ar", "en", "2.2", "Mozilla Firefox Translations 2.2", { \
    /* FILE */ {"aren-v2.2-model.intgemm.alphas.bin", 31561787, "7b7af0282dc5f4d8805b9a298c2fa828967e3f09ca10f1942ebeea0b2cfc12fa", "model"}, \
    /* FILE */ {"aren-v2.2-lex.50.50.s2t.bin", 4627200, "4b45f14dbea40d368093a13563fc1ca48457ee70c1291c82b206f3baff210081", "lex"}, \
    /* FILE */ {"aren-v2.2-vocab.spm", 860035, "51b4ee3f828d10015464523d0b4f5a6c086b0b2a9bde716a581001cf6c260366", "vocab"}}}, \
  {"en", "ar", "2.2", "Mozilla Firefox Translations 2.2", { \
    /* FILE */ {"enar-v2.2-model.intgemm.alphas.bin", 31561787, "ae659d7045fc2e5d6ba50583586a5d94ee4358d92c019847e37b57a0e627faa8", "model"}, \
    /* FILE */ {"enar-v2.2-lex.50.50.s2t.bin", 3139692, "2b7194817c5dd9225ca90c0d908cc92e1d6d1f45625781a5feb037ac568d6a61", "lex"}, \
    /* FILE */ {"enar-v2.2-vocab.spm", 863591, "8d93c54aa5e2044c416ec680b5ff9af0227bd698521666e8b1a1ea1b041fbae8", "vocab"}}}

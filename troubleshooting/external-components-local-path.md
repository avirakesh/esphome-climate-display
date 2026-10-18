# `external_components` local path doesn't exist on the build machine

## Symptom

`esphome config`/`compile` fails before any C++ is generated:

```
Failed config

external_components: [source config/test-broken.yaml:47]
  - source:
      type: local

      Could not find directory '/Users/biteonh2o/projects/esphome-climate-display/components'.
      Please make sure it exists (full path: ...).
      path: /Users/biteonh2o/projects/esphome-climate-display/components
    components:
      - climate_display
```

Or — if the path exists but the module import itself errors — the loader
**silently swallows the import error** and the failure surfaces much later as
`Unknown widget type: climate_display` during `lvgl:` page validation, which
points at the wrong place entirely.

## Root cause

`external_components.source.path` was an **absolute local path** copied from
another machine (e.g. a macOS `/Users/...` path built on a Linux box).
ESPHome's external-components loader is purely lazy: it only imports the
module when the domain (`climate_display:`) is a top-level config key, and a
nonexistent path fails at import time — or, for other import errors, is
swallowed and only shows up as the unknown-widget error.

The working config in the same directory (`config/test.yaml`) used the
portable relative form:

```yaml
external_components:
  - source:
      type: local
      path: ../components
    components: [climate_display]
```

## Fix

Use a **relative path** (resolved against the config file's directory) instead
of an absolute one, so the config builds on any machine with the same layout:

```yaml
path: ../components
```

## Prevention

- Never commit absolute local paths in `external_components`; relative paths
  or `github://` sources are the portable choices.
- If you ever see `Unknown widget type: climate_display` even though a
  `climate_display:` section exists, suspect a swallowed import error in the
  component module — check the `external_components` source path first.

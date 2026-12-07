# A pushed widget option is "invalid" — the git external-component cache is stale

## Symptom

`esphome config example-elecrow-crowpanels-2.1.yaml` fails with

```
[backlight] is an invalid option for [climate_display]. Please check the indentation.
```

even though the commit that adds the option is already on the branch the config
references (`ref: main`), the indentation is correct, and the same widget block
validates fine from a `type: local` source pointing at this repo's
`components/` (the repo's own test configs, in the gitignored `config/`).

## Root cause

ESPHome clones a `type: git` external component into
`.esphome/external_components/<hash>/` (next to the config) and only re-fetches
it after the source's `refresh` period — **default `1d`**
(ESPHome's own `esphome/components/external_components/__init__.py`). Pushing new commits to `ref:
main` within that window changes nothing: validation runs against the clone
made when the cache was created (here: from before the standby/brightness
options existed). The pinned commit is visible with:

```sh
git -C .esphome/external_components/<hash> log -1 --oneline
```

## Fix

Delete the stale clone (and its lock) to force a re-fetch:

```sh
rm -rf .esphome/external_components/<hash> .esphome/external_components/<hash>.lock
esphome config example-elecrow-crowpanels-2.1.yaml
```

or add `refresh: 0s` to the git source to re-fetch on every run. For day-to-day
work in *this* repo, use the local-path source (`path: ../components`, in one of
the repo's own `config/` test configs — `config/` is gitignored) while
iterating; validate the example configs (git source) only after pushing, and expect
a first run to pull the new clone.

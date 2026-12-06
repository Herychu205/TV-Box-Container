# Image catalog

`apps.json` is the list the menu shows under **Images → Browse the catalog**. It is plain JSON:

```json
{
  "version": 1,
  "updated": "2026-12-06",
  "apps": [
    { "name": "Alpine shell", "image": "alpine:3.19", "arch": "all", "size": "~3 MB",
      "desc": "a 3 MB Linux with a shell; the smallest thing that runs a command" }
  ]
}
```

| key | meaning |
|---|---|
| `name` | what the menu shows, short |
| `image` | the ref that is passed to `pull` unchanged (`repo/name:tag`) |
| `arch` | `all`, or a note like `aarch64` — informational only |
| `size` | roughly what it costs on disk, informational |
| `desc` | one sentence: what it is for (the menu wraps it over three lines) |

Rules the loader follows:

- The file is fetched once from
  `https://raw.githubusercontent.com/NAMKHANH145/TV-Box-Container/main/catalog/apps.json`
  and cached at `/var/lib/minicontainer/catalog.json` (or `~/.cache/minicontainer/catalog.json`
  when that directory is not writable). Later visits read the cache, so the screen works offline.
- `MC_CATALOG_URL=https://…/apps.json` fetches from somewhere else;
  `MC_CATALOG_FILE=/path/apps.json` uses a local file and never touches the network.
- An entry without `image` is skipped; an unreadable or invalid file shows a page explaining how
  to point at a different one. Nothing in the catalog is executed — a wrong entry can only make
  `pull` fail.

To add an app: edit `apps.json`, keep it valid JSON, open a PR. Only images that actually pull on
the S905W (aarch64, Docker Hub library or a well-known namespace) should go in.

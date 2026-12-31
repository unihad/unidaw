# Product name unidaw

Status: accepted (2026-11-19)

## Context

So far the product was named after its daemon "dawd". Before the first
public release the name was checked for trademarks: package sources and
market clear, manual checks at DPMA and EUIPO done. The public repo lives
under the launch org `unihad`.

## Decision

- The product is called **unidaw**.
- Public repo: https://github.com/unihad/unidaw (no own org name
  "unidaw").

## Consequences

- Everything users see is called unidaw: README and project files, Flow
  UI, op `about`, binary `unidaw`, starters `unidaw-start` and
  `unidaw-fetch-models`, AppImage `unidaw-<version>-x86_64.AppImage`,
  MCP server `mcp/unidaw_mcp.py` with the tools `unidaw_start` and
  `unidaw_command`, Claude Code plugin `unidaw@unihad`, MCP bundle
  `unidaw-mcp-<version>.mcpb`.
- Environment variables are called `UNIDAW_*` (before `DAWD_*`), OSC
  addresses `/unidaw/…` (before `/dawd/…`).
- Folders in the user account: `~/.config/unidaw`, `~/.local/state/unidaw`,
  `~/.local/share/unidaw`. If only `~/.config/dawd` exists, unidaw keeps
  using that folder (libraries, references, tokens stay valid).
- Internally "dawd" stays where a change would break data or behaviour or
  only rearrange code: source folder `dawd/`, C++ namespace and classes,
  file formats (`.dawdpreset`, `.dawd-origins.json`, track names of the
  matrix in projects), the value `dawd` of `pluginHosting` (plugin in
  process), keys in the browser storage of the UI.

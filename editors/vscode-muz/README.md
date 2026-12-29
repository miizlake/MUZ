# MUZ Language Extension (Local Template)

This folder provides a VS Code-compatible language extension structure for **MUZ 0.5.0** (`.muz` files). It is **not** published to the VS Code Marketplace.

## Included
- TextMate grammar (`syntaxes/muz.tmLanguage.json`)
- Language configuration (`language-configuration.json`)
- Code snippets (`snippets/muz.json`)

## Connecting the MUZ Language Server (`muz lsp`)
Build MUZ (`make -j4`) and point your LSP client at:
```json
{
  "command": "/path/to/build/muz",
  "args": ["lsp"],
  "filetypes": ["muz"]
}
```
The server communicates via standard JSON-RPC 2.0 over stdio (`Content-Length` framing) and performs purely static analysis (never executing user programs).

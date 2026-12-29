# MUZ 0.5.0 Language Server & Editor Integration

## Language Server (`muz lsp`)
Communicates via standard **JSON-RPC 2.0 over stdio** (`Content-Length: N\r\n\r\n{...}` framing) with a 4 MiB message size limit. It performs strictly static analysis (never executing user programs).

Supported methods:
- `initialize`, `initialized`, `shutdown`, `exit`
- `textDocument/didOpen`, `didChange`, `didClose`, `didSave`
- `textDocument/publishDiagnostics` (syntax, semantic, and lint)
- `textDocument/hover`, `completion`, `signatureHelp`
- `textDocument/definition`, `references`, `rename`
- `textDocument/documentSymbol`, `workspace/symbol`
- `textDocument/formatting`, `textDocument/codeAction`
- `workspace/didChangeConfiguration`

## Editor Extension Template (`editors/vscode-muz/`)
Includes `package.json`, `language-configuration.json`, `syntaxes/muz.tmLanguage.json`, and `snippets/muz.json`.
> **Status note**: This is a local VS Code-compatible extension template and is **not** published to any marketplace.

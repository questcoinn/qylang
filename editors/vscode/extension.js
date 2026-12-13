// qylang 언어 서버(qylang lsp)를 띄워 VS Code와 연결한다 (docs/internals/editors.md)
const vscode = require('vscode');
const { LanguageClient } = require('vscode-languageclient/node');

let client;

function activate() {
  const command = vscode.workspace.getConfiguration('qylang').get('server.path') || 'qylang';
  client = new LanguageClient(
    'qylang',
    'qylang',
    { command, args: ['lsp'] },
    { documentSelector: [{ scheme: 'file', language: 'qylang' }] },
  );
  client.start().catch((err) => {
    vscode.window.showErrorMessage(`qylang: cannot start the language server '${command} lsp': ${err.message}`);
  });
}

function deactivate() {
  return client ? client.stop() : undefined;
}

module.exports = { activate, deactivate };

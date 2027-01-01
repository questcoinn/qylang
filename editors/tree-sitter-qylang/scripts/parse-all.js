// 저장소의 모든 qylang 프로그램(examples/, tests/run/, std/)을 파싱해 에러 노드가 없는지 확인한다.
// tree-sitter 문법은 컴파일러 파서와 따로 관리하므로, 실제 코드를 모두 읽을 수 있는지로 어긋남을 잡는다.
const { execFileSync } = require('child_process');
const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '../../..');
const dirs = ['examples', 'tests/run', 'std'];

function collect(dir, out) {
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, entry.name);
    if (entry.isDirectory()) collect(p, out);
    else if (entry.name.endsWith('.qy')) out.push(p);
  }
  return out;
}

const files = dirs.flatMap((d) => collect(path.join(root, d), []));
// node_modules/.bin/tree-sitter는 윈도우에서 바로 실행할 수 없는 셸 스크립트라, 그 스크립트가 부르는 cli.js를 node로 실행한다
const cli = path.join(__dirname, '..', 'node_modules', 'tree-sitter-cli', 'cli.js');
let failed = 0;
for (const file of files) {
  try {
    execFileSync(process.execPath, [cli, 'parse', '--quiet', file], { cwd: path.join(__dirname, '..'), stdio: 'pipe' });
  } catch (e) {
    failed++;
    console.log(String(e.stdout).trim() || `${path.relative(root, file)}: parse failed`);
  }
}
console.log(`parsed ${files.length} files, ${failed} with errors`);
process.exit(failed === 0 ? 0 : 1);

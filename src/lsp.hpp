// 언어 서버(LSP). 에디터와 표준 입출력으로 메시지를 주고받는다 (docs/internals/lsp.md).
#pragma once

namespace qy {

// 에디터가 exit를 보낼 때까지 메시지를 처리한다. shutdown 뒤에 exit를 받으면 0, 아니면 1.
int run_lsp();

}  // namespace qy

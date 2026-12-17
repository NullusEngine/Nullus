# P1-A 文件变更清单

相对本轮开始时保留的 P1-01 本地基线生成；Git 中 Tools/AI 原本尚未跟踪。所有变更均在 Tools/AI 内。

## 新增

- docs/P1A-CHANGESET.md
- docs/VALIDATION-P1A.md

- contracts/v2/control.schema.json
- contracts/v2/verification-vectors.json
- docs/AUTHORIZATION.md
- docs/P1A-AUDIT.md
- scripts/generate-verification-vectors.mjs
- scripts/state-permissions.ps1
- src/authority-state.ts
- src/capability-authority.ts
- src/connection-auth.ts
- src/console-display.ts
- src/console-main.ts
- src/database.ts
- src/editor-grant-verifier.ts
- src/private-files.ts
- src/rate-limit.ts
- src/signatures.ts
- tests/auth-helpers.ts
- tests/auth-recovery.test.ts
- tests/authority.test.ts
- tests/fixtures/auth-transaction-crash.ts
- tests/migration.test.ts
- tests/private-files.test.ts
- tests/vectors.test.ts
- tests/wire-auth.test.ts

## 修改

- README.md
- docs/PROTOCOL.md
- docs/SCOPE.md
- docs/VALIDATION.md
- package-lock.json
- package.json
- scripts/generate-contracts.mjs
- src/adapter-main.ts
- src/adapter.ts
- src/cli.ts
- src/contracts.generated.ts
- src/control-client.ts
- src/control-host.ts
- src/host-main.ts
- src/operation-store.ts
- src/validation.ts
- src/version.ts
- tests/contracts.test.ts
- tests/helpers.ts
- tests/host.test.ts
- tests/mcp.test.ts
- tests/recovery.test.ts
- tsconfig.json

## 移除

- src/access.ts

contracts/v1/control.schema.json 与 P1-01 基线逐字节一致；未删除旧 Operation/Receipt 数据契约。

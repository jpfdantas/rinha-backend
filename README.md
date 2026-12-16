# Rinha de Backend 2023 Q3 — C23 + Meson + Conan

Implementação da API de **pessoas** da [Rinha de Backend (Edição 2023 Q3)](https://github.com/zanfranceschi/rinha-de-backend-2023-q3) escrita em **C23 (`-std=c23`)**, compilada com **Meson + Conan 2** e executada sobre **PostgreSQL 17** e **Nginx** dentro do limite oficial de **1.5 CPU** e **3.0 GB RAM**.

## Estrutura do Código

Organização vertical inspirada em pacotes Go — código interno em inglês e apenas o contrato externo (rotas `/pessoas`, `/contagem-pessoas`, JSON e schema SQL) em português:

```text
src/
├── main.c                  # Composition root: CLI (--migrate) e inicialização do servidor
├── config.{h,c}            # Configuração estrita via variáveis de ambiente (12-Factor)
├── log.{h,c}               # Logs estruturados (JSON/texto) em stdout/stderr
├── migrate.{h,c}           # Executor idempotente de migrações SQL (--migrate)
├── buf.{h,c}               # Buffer dinâmico com limite máximo
├── util.{h,c}              # UTF-8, data ISO, UUID v4, escape LIKE, literal TEXT[]
├── http.{h,c}              # HTTP/1.1 puro (sem conhecimento do domínio)
├── pg_pool.{h,c}           # Pool assíncrono libpq genérico
├── server.{h,c}            # Reactor epoll genérico com graceful draining (SHUTDOWN_TIMEOUT_MS)
└── people/                 # Fatia vertical do recurso /pessoas
    ├── person.{h,c}        # DTOs, validação de domínio e JSON (yyjson)
    ├── repository.{h,c}    # Prepared statements SQL e decodificação PGresult
    └── handler.{h,c}       # Roteamento /pessoas, /pessoas/:id, /contagem-pessoas
db/
└── migrations/             # Migrações SQL versionadas e idempotentes
tests/
├── config_test.c
├── log_test.c
├── util_test.c
├── http_test.c
└── people/
    ├── person_test.c
    └── handler_test.c
```

## Arquitetura

- **Reactor único (`epoll`) single-thread**: zero locks, zero `pthread`, memória baixa (~10–20 MB por instância), keep-alive HTTP/1.1, suporte a pipelining, `Transfer-Encoding: chunked`, `timerfd` (backoff/idle/timeout) e `signalfd` (graceful shutdown em `SIGINT`/`SIGTERM`).
- **`libpq` assíncrono com pool pré-alocado**: conexões não-bloqueantes registradas diretamente no `epoll` (`PQconnectStart`/`PQconnectPoll` → `PQsendPrepare` → `PQsendQueryPrepared`), fila FIFO de espera quando o pool satura e drenagem segura caso o cliente desconecte no meio de uma query.
- **JSON via `yyjson` (Conan)**: parsing estrito para `POST /pessoas` (distinguindo `400` e `422`) e serialização segura usando `array_to_json(stack)::text` do PostgreSQL via `yyjson_mut_obj_add_raw`.
- **PostgreSQL 17 durável (`logged`, `fsync=on`, `synchronous_commit=on`)**: coluna gerada `busca` usando função `IMMUTABLE` `stack_to_search_text(TEXT[])` e índice GIN `pg_trgm`.
- **Dependências locais via Conan 2 + Meson**: `yyjson` e `libpq` declarados em `conanfile.txt` e travados em `conan.lock`, instalados e compilados estaticamente em `.conan2/` (`CONAN_HOME=$(CURDIR)/.conan2`), integrados ao `meson.build` via `PkgConfigDeps` + `MesonToolchain`, indexados pelo `clangd` e empacotados em **Distroless Debian 13** (`gcr.io/distroless/base-nossl-debian13:nonroot`).
- **Conformidade 12-Factor App**: configuração obrigatória via ambiente (`DB_URL`, `PORT`, `SHUTDOWN_TIMEOUT_MS`, `LOG_LEVEL`, `LOG_FORMAT`, `MIGRATIONS_DIR`), logs estruturados em `stdout`/`stderr`, *graceful shutdown* com drenagem de requisições em voo e processo administrativo `--migrate` com `schema_migrations` e `pg_advisory_lock`.

## Limites de Recursos (`compose.yaml`)

| Serviço | CPU | Memória |
|---|---:|---:|
| `nginx` (`1.27-alpine`) | `0.20` | `100MB` |
| `api01` (`rinha_server`) | `0.35` | `200MB` |
| `api02` (`rinha_server`) | `0.35` | `200MB` |
| `db` (`postgres:17-alpine`) | `0.60` | `2500MB` |
| **Total** | **`1.50`** | **`3000MB`** |

## Contrato da API

- `POST /pessoas` → `201 Created` (`Location: /pessoas/<uuid>`), `400` ou `422`
- `GET /pessoas/<id>` → `200 OK` ou `404 Not Found`
- `GET /pessoas?t=<termo>` → `200 OK` (array JSON até 50 itens) ou `400 Bad Request`
- `GET /contagem-pessoas` → `200 OK` (`text/plain`)

## Build e Testes com Podman / Docker

Rodar os testes unitários C23 (incluindo AddressSanitizer + UBSan) dentro do stage `test`:

```bash
podman build --target test -f Containerfile -t rinha-c23-test .
```

Subir a stack completa na porta `9999`:

```bash
podman compose -f compose.yaml up -d --build
# ou com Docker:
docker compose -f compose.yaml up -d --build
```

Executar o smoke test E2E:

```bash
./scripts/smoke_test.sh http://localhost:9999
```

Verificar uso do índice `pg_trgm`:

```bash
podman compose -f compose.yaml exec db psql -U rinha -d rinha -c \
  "EXPLAIN SELECT id, apelido, nome, nascimento::text, array_to_json(stack)::text FROM pessoas WHERE busca ILIKE '%postgres%' ESCAPE '\\' LIMIT 50;"
```

Encerrar a stack:

```bash
podman compose -f compose.yaml down -v
```

## Build Local no Fedora 45

Para compilar e testar diretamente no host (sem container):

```bash
sudo dnf install -y gcc meson ninja-build cmake perl-core libasan libubsan clang-tools-extra conan
```

Depois, dentro do repositório (todas as dependências são baixadas e compiladas em `.conan2/`):

```bash
make build     # gera build/rinha_server e build/compile_commands.json
make test      # roda os testes unitários
make asan      # roda os testes com AddressSanitizer + UBSan
make release   # gera build-release/rinha_server com -O3 + LTO
```

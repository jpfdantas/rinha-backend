CREATE EXTENSION IF NOT EXISTS pg_trgm;

-- array_to_string is STABLE in PostgreSQL 17 and cannot appear directly in a
-- GENERATED STORED column expression; wrap it in an IMMUTABLE function.
CREATE OR REPLACE FUNCTION stack_to_search_text(stack TEXT[])
RETURNS TEXT
LANGUAGE sql
IMMUTABLE
PARALLEL SAFE
AS $$
    SELECT COALESCE(array_to_string(stack, ' '), '');
$$;

CREATE TABLE IF NOT EXISTS pessoas (
    id         UUID PRIMARY KEY,
    apelido    VARCHAR(32) NOT NULL UNIQUE,
    nome       VARCHAR(100) NOT NULL,
    nascimento DATE NOT NULL,
    stack      TEXT[],
    busca      TEXT GENERATED ALWAYS AS (
        nome || ' ' || apelido || ' ' || stack_to_search_text(stack)
    ) STORED
);

CREATE INDEX IF NOT EXISTS idx_pessoas_busca_trgm
    ON pessoas USING GIN (busca gin_trgm_ops);

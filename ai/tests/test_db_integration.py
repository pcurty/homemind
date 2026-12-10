import os

import pytest

from homemind_ai.db import AiDatabase

pytestmark = pytest.mark.skipif(
    "HOMEMIND_TEST_DATABASE_URL" not in os.environ, reason="needs a database with the HomeMind schema"
)


def test_queries_run_against_a_real_database() -> None:
    db = AiDatabase(os.environ["HOMEMIND_TEST_DATABASE_URL"])

    assert db.load_history(1.5) is not None
    assert db.evaluation_data(0) is not None
    assert db.connected

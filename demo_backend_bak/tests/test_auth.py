from auth import login


def test_login_ok():
    assert login("alice", "secret123")["user"] == "alice"


def test_login_bad_password():
    assert login("alice", "wrong") is None

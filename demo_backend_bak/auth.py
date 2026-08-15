USERS = {"alice": "secret123", "bob": "hunter2"}


def login(username, password):
    if USERS.get(username) == password:
        return {"user": username, "token": f"token-{username}"}
    return None

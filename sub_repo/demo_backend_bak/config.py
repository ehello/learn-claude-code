import json
from pathlib import Path


def load_config(path="config.json"):
    text = Path(path).read_text()
    return json.loads(text)

import json
from pathlib import Path

from jsonschema import Draft202012Validator


def main():
    directory = Path(__file__).resolve().parent
    schema_path = directory.parent.parent / "sdk" / "schema" / "mod.schema.json"
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    corpus = json.loads((directory / "manifest_contract.json").read_text(encoding="utf-8"))
    Draft202012Validator.check_schema(schema)
    validator = Draft202012Validator(schema)
    for case in corpus["manifests"]:
        document = corpus["manifest"] | case["patch"]
        errors = list(validator.iter_errors(document))
        if (not errors) != case["schema"]:
            details = "; ".join(error.message for error in errors) or "schema accepted the manifest"
            raise SystemExit(f"{case['name']}: {details}")
    print(f"Manifest schema: {len(corpus['manifests'])} cases passed")


if __name__ == "__main__":
    main()
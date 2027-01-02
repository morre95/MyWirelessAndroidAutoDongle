"""Write an offline preview containing the shared API fixtures to stdout."""
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIXTURES = HERE.parents[1] / 'tests/fixtures/admin'


def preview():
    samples = {f.stem: json.loads(f.read_text()) for f in sorted(FIXTURES.glob('*.json'))}
    document = (HERE / 'index.html').read_text()
    # The generated example stays offline even if hosted on an HTTPS server.
    document = document.replace("connect-src 'self'", "connect-src 'none'")
    document = document.replace('<html lang="sv">', '<html lang="sv" data-offline>')
    # JSON values cannot terminate the data block, even for hostile test data.
    return document.replace('id="samples">{}</script>',
                            'id="samples">' + json.dumps(samples).replace('<', r'\u003c') + '</script>')


if __name__ == '__main__':
    print(preview())

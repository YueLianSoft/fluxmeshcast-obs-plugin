import io
import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from scripts.publish import publish, PREFIX


class MemoryBucket(dict):
    def object_exists(self, key):
        return key in self

    def get_object(self, key):
        return io.BytesIO(self[key])

    def put_object(self, key, data, headers):
        if headers.get('x-oss-forbid-overwrite') and key in self:
            raise ValueError(key)
        self[key] = data


class PublishTest(unittest.TestCase):
    def test_feed(self):
        import hashlib
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            dist = build / 'dist'
            dist.mkdir()
            from scripts.publish import FILES
            for name in FILES:
                (dist / name).write_bytes(b'example')
            tag = 'v1.0.0'
            manifest = dict(version=tag, installerSha256=hashlib.sha256(b'example').hexdigest())
            (build / 'latest.json').write_text(json.dumps(manifest))
            bucket = MemoryBucket()
            with patch.dict(os.environ, GITHUB_REF_NAME=tag):
                publish(bucket, build)
                self.assertEqual(list(bucket)[-1], PREFIX + 'latest.json')
                publish(bucket, build)
                self.assertEqual(len(json.loads(bucket[PREFIX + 'changelog.json'])['releases']), 1)
                (dist / 'source.zip').write_bytes(b'changed')
                with self.assertRaisesRegex(ValueError, 'Different content'):
                    publish(bucket, build)
            manifest['version'] = 'v0.9.0'
            (build / 'latest.json').write_text(json.dumps(manifest))
            with patch.dict(os.environ, GITHUB_REF_NAME=manifest['version']):
                with self.assertRaisesRegex(ValueError, 'downgrade'):
                    publish(bucket, build)

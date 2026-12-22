"""Upload immutable assets first, then update the two public indexes."""
import hashlib
import json
import os
import re
from pathlib import Path

PREFIX = 'plugins/obs/'
FILES = ('fluxmeshcast-obs-setup-x64.exe', 'fluxmeshcast-obs-x64.zip',
         'source.zip', 'SHA256SUMS.txt')


def version(tag):
    if not re.fullmatch(r'v\d+\.\d+\.\d+', tag):
        raise ValueError(tag)
    return tuple(map(int, tag[1:].split('.')))


def publish(bucket, build):
    latest = json.loads((build / 'latest.json').read_bytes())
    tag = latest['version']
    number = version(tag)
    if tag != os.environ['GITHUB_REF_NAME']:
        raise ValueError('Tag mismatch')
    log = PREFIX + 'changelog.json'
    history = json.loads(bucket.get_object(log).read())['releases'] if bucket.object_exists(log) else []
    if history and version(history[0]['version']) > number:
        raise ValueError('Refusing to downgrade the plugin feed')
    for name in FILES:
        key = PREFIX + 'releases/' + tag + '/' + name
        data = (build / 'dist' / name).read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        if name.endswith('.exe') and digest != latest['installerSha256']:
            raise ValueError('Installer checksum mismatch')
        if bucket.object_exists(key):
            if hashlib.sha256(bucket.get_object(key).read()).hexdigest() != digest:
                raise ValueError('Different content already exists at ' + key)
        else:
            bucket.put_object(key, data, headers={'x-oss-forbid-overwrite': 'true'})
    history = [latest] + [item for item in history if item['version'] != tag]
    for key, content in [(log, {'releases': history}), (PREFIX + 'latest.json', latest)]:
        bucket.put_object(key, json.dumps(content, ensure_ascii=False).encode(),
                          headers={'Content-Type': 'application/json', 'Cache-Control': 'no-cache'})


if __name__ == '__main__':
    import oss2
    auth = oss2.AuthV4(os.environ['OSS_ACCESS_KEY_ID'], os.environ['OSS_ACCESS_KEY_SECRET'])
    target = oss2.Bucket(auth, os.getenv('OSS_UPLOAD_ENDPOINT') or 'https://download.fmc.yueliansoft.com',
                         os.environ['OSS_BUCKET'], region=os.environ['OSS_REGION'], is_cname=True)
    publish(target, Path('build'))

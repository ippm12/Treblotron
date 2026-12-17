"""Check a separate revision of a closed pending session using the training checker."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def supplement(manifest, evidence, note, original):
    for field in ('setup', 'operator', 'lighting', 'dart_set'):
        if not str(manifest.get(field) or '').strip():
            manifest[field] = evidence[field]
    for cam, metadata in manifest['cameras'].items():
        if not metadata.get('device_clock'):
            raise ValueError(f'{cam} has no device timestamp. Cannot reconstruct a clock.')
        for field in ('serial', 'settings'):
            recorded = metadata.get(field)
            supplied = evidence.get('cameras', {}).get(cam, {}).get(field)
            if field == 'serial' and recorded and supplied and recorded != supplied:
                raise ValueError(f'{cam} serial mismatch')
            if not str(recorded or '').strip():
                metadata[field] = supplied
            value = metadata[field]
            if not isinstance(value, str) or not value.strip() or value.startswith('REPLACE-'):
                raise ValueError(f'{cam} requires real {field}')
    for key, calibration in manifest['calibrations'].items():
        cam = calibration['camera']
        candidates = [c for c in evidence.get('calibrations', {}).values() if c['camera'] == cam]
        if len(candidates) > 1:
            raise ValueError(f'Ambiguous calibration for {cam}')
        if candidates:
            supplied = candidates[0]
            if 'H720' in supplied:
                manifest['calibrations'][key] = supplied
            elif 'landmarks' in supplied:
                calibration['landmarks'] = supplied['landmarks']
        if manifest['calibrations'][key].get('method') == 'illustrative front view':
            raise ValueError('Replace the illustrative geometry with measurements')
    manifest['revision'] = {'note': note, 'source_sha256': hashlib.sha256(original).hexdigest()}
    manifest.pop('missing_evidence', None)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pending_session', type=Path)
    parser.add_argument('evidence', type=Path)
    parser.add_argument('checker', type=Path)
    parser.add_argument('--note', required=True)
    args = parser.parse_args()
    source = args.pending_session.resolve()
    if source.parent.name != 'pending' or not source.is_dir() or not args.note.strip():
        parser.error('Choose a closed pending/SESSION directory and provide an audit note')
    root = source.parent.parent
    evidence = json.loads(args.evidence.read_text(encoding='utf-8-sig'))
    destination = root / 'validated' / source.name
    if destination.exists() or (root / 'data' / source.name).exists():
        parser.error('Session already present in validated or data')
    # Reject missing clocks before copying what might be gigabytes of images.
    revisions = {}
    for path in source.glob('*/visit.json'):
        original = path.read_bytes()
        manifest = json.loads(original)
        supplement(manifest, evidence, args.note, original)
        revisions[path.relative_to(source)] = manifest
    if not revisions:
        parser.error('No visits')
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        copy = Path(tmp) / 'data' / source.name
        shutil.copytree(source, copy)
        for relative, revision in revisions.items():
            (copy / relative).write_text(json.dumps(revision, indent=2, allow_nan=False),
                                         encoding='utf-8')
        preview = Path(tmp) / 'preview.png'
        subprocess.run([sys.executable, '-B', args.checker, copy.parent, '--full',
                        '--preview', preview], check=True)
        destination.parent.mkdir(exist_ok=True)
        copy.rename(destination)
        preview.rename(destination.with_suffix('.png'))
    print('Review before admission', destination, destination.with_suffix('.png'))


if __name__ == '__main__':
    main()

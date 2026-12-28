"""Run with the path to a built zrowui CLI on macOS. Add --slow to check the 30s timer."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


cli = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as tmp:
    cfg = Path(tmp) / 'pack.json'
    config = dict(app='com.example.progress', name='Example', executable='Example',
                  main_binary='example', version='1.0.0',
                  updates=dict(url='https://example.com', deltas=1),
                  build=[['/bin/echo', '--password', 'not-for-logs'],
                         ['/bin/cp', '/usr/bin/true', 'example']])
    cfg.write_text(json.dumps(config))

    def run(*args, code=0):
        result = subprocess.run([cli, 'release', '--channel', 'canary', '--config', cfg,
                                 '--ad-hoc', '--out', str(Path(tmp) / 'dist'), *args],
                                cwd=tmp, capture_output=True, text=True, timeout=60)
        assert result.returncode == code, result.stderr
        assert 'not-for-logs' not in result.stderr
        if code:
            assert not result.stdout
        else:
            assert json.loads(result.stdout)['ok']
        return result.stderr

    assert not run('--quiet', '--dry-run')
    assert '--quiet' in run('--quiet', '--verbose', code=2)
    dry = run('--dry-run')
    assert 'Dry run complete' in dry and 'Running build' not in dry and 'Target:' not in dry
    assert 'Target:' in run('--verbose', '--dry-run')
    log = run('--verbose')
    assert log.index('Running build command 1/2') < log.index('Assembling and signing')
    assert 'App archive:' in log and 'No older app' in log and 'Release ready locally' in log
    assert 'Encoding app delta 1 -> 2' in run()
    config['build'] = [['/usr/bin/false']]
    cfg.write_text(json.dumps(config))
    error = run(code=1)
    assert 'release failed' in error and 'Release ready' not in error
    assert 'release failed' in run('--quiet', code=1)
    if '--slow' in sys.argv:
        config['build'] = [['/bin/sleep', '32']]
        cfg.write_text(json.dumps(config))
        slow = run()
        assert 'Still running (00:30): Running build command 1/1' in slow, slow

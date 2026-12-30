from pathlib import Path
import shutil

NAME = 'integration/high_scores'


def run(context, render=False):
    exe, output = context.executable(NAME, [Path(__file__).with_name('high_scores_test.cpp')],
                                     private_access=True, fonts=True)
    for directory in ('assets/games/minigolf/courses', 'assets/images/kenney_input-prompts_1.4.1'):
        shutil.copytree(context.build / 'bin' / directory, output / directory, dirs_exist_ok=True)
    scores = output / 'config/high_scores.json'
    scores.unlink(missing_ok=True)
    print(context.run(exe, output, 'play', render=True).stdout, end='')
    assert scores.exists()
    print(context.run(exe, output, 'reload', render=True).stdout, end='')
    valid = scores.read_bytes()
    # Unknown versions and damaged files should survive a save attempt.
    for data in (b'{"version":2,"boards":[]}', b'{"version":1,"boards":['):
        scores.write_bytes(data)
        context.run(exe, output, 'invalid', render=True)
        assert scores.read_bytes() == data
    scores.write_bytes(valid)
    print('PASS preserves unreadable and newer high score files')

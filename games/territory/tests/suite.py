from pathlib import Path
import shutil

NAME = 'territory'


def run(context, render=False):
    exe, output = context.executable(NAME, [Path(__file__).with_name('territory_test.cpp')],
                                     fonts=True, private_access=True)
    (output / 'config/high_scores.json').unlink(missing_ok=True)
    audio = Path('assets/games/territory/audio')
    shutil.copytree(context.build / 'bin' / audio, output / audio, dirs_exist_ok=True)
    print(context.run(exe, output).stdout, end='')

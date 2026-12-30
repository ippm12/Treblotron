from pathlib import Path
import shutil

NAME = 'integration/announcers'


def run(context, render=False):
    exe, output = context.executable(NAME, [Path(__file__).with_name('announcers_test.cpp')],
                                     private_access=True, fonts=True)
    shutil.copytree(context.build / 'bin/assets/audio', output / 'assets/audio', dirs_exist_ok=True)
    for game in ('x01', 'minigolf', 'dartfleet', 'cricket'):
        assets = Path('assets/games') / game
        shutil.copytree(context.build / 'bin' / assets, output / assets, dirs_exist_ok=True)
    print(context.run(exe, output, render=True).stdout, end='')

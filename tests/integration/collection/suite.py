from pathlib import Path
import shutil

NAME = 'integration/collection'

def run(context, render=False):
    exe, output = context.executable(NAME, [Path(__file__).with_name('collection_test.cpp')],
                                     private_access=True, fonts=True)
    shutil.copytree(context.build / 'bin/assets/audio', output / 'assets/audio', dirs_exist_ok=True)
    courses = Path('assets/games/minigolf/courses')
    shutil.copytree(context.build / 'bin' / courses, output / courses, dirs_exist_ok=True)
    print(context.run(exe, output, render=True).stdout, end='')

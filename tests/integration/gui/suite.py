from pathlib import Path

NAME = 'integration/gui'


def run(context, render=False):
    exe, output = context.executable(NAME, [Path(__file__).with_name('gui_test.cpp')],
                                     private_access=True, fonts=True)
    context.menu_assets(output)
    print(context.run(exe, output, *(['--render'] if render else []), render=True, timeout=120).stdout, end='')

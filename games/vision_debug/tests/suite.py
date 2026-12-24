from pathlib import Path

NAME = 'vision/debug'

def run(context, render=False):
    exe, output = context.executable(NAME, [Path(__file__).with_name('visit_test.cpp')],
                                     private_access=True, fonts=True)
    print(context.run(exe, output, render=True).stdout, end='')

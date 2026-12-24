from pathlib import Path
NAME = 'detect/collection'

def run(context, render=False):
    exe, output = context.executable(NAME, [Path(__file__).with_name('collection_test.cpp')])
    print(context.run(exe, output).stdout, end='')
    if any(item.endswith('/detect/dart_detector.cpp.obj') for item in context.link):
        exe, output = context.executable(NAME + '/pickup', [Path(__file__).with_name('pickup_test.cpp')],
                                         test_backend=True)
        print(context.run(exe, output).stdout, end='')

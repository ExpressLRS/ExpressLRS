Import("env")
import os, shutil

os.chdir('html')
target_name = env['PIOENV'].upper()
build_flags = env['BUILD_FLAGS']

type = 'tx' if '_TX_' in target_name else 'rx'
is8285 = '-8285' if 'ESP8285' in env['PIOENV'] else ''
radio_flags = {
    'sx128x': '-DRADIO_SX128X=1',
    'sx127x': '-DRADIO_SX127X=1',
    'lr1121': '-DRADIO_LR1121=1',
    'lr2021': '-DRADIO_LR2021=1',
}
chip = next((chip for chip, flag in radio_flags.items() if flag in build_flags), '')

shutil.copy(f'headers/web-{chip}-{type}{is8285}.h', '../include/WebContent.h')

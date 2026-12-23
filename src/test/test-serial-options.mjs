import assert from 'node:assert/strict'
import {SERIAL_OPTIONS1, SERIAL_OPTIONS2, SERIAL_OPTIONS3} from '../html/src/utils/globals.js'
import {_renderOptions} from '../html/src/utils/libs.js'
import {readFileSync} from 'node:fs'
import {createRequire} from 'node:module'

const require = createRequire(new URL('../html/package.json', import.meta.url))
const {parseSync} = require('@babel/core')

const options = _renderOptions(SERIAL_OPTIONS1, 11)
assert.deepEqual(options[11].values, ['11', true, 'SRXL2'])
const legacy = ['CRSF', 'Inverted CRSF', 'SBUS', 'Inverted SBUS', 'SUMD', 'DJI RS Pro', 'HoTT Telemetry', 'MAVLink', 'DisplayPort', 'GPS', 'Scorpion Telemetry']
for (const [value, label] of legacy.entries()) {
    assert.equal(options[value].values[2], label)
}
assert.deepEqual(options[10].values, ['10', false, 'Scorpion Telemetry'])
assert.deepEqual(options[12].values, ['12', false, 'SRXL2 Air'])
assert.deepEqual(options[13].values, ['13', false, 'AirPort'])
assert.equal(SERIAL_OPTIONS1.length - 1, 13)
assert.equal(SERIAL_OPTIONS2[12], 'Scorpion Telemetry')
assert.deepEqual(SERIAL_OPTIONS3, SERIAL_OPTIONS2.slice(0, 13))
assert.equal(SERIAL_OPTIONS2[13], 'SRXL2')
assert.deepEqual(_renderOptions(SERIAL_OPTIONS2, 13)[13].values, ['13', true, 'SRXL2'])
assert.deepEqual(_renderOptions(SERIAL_OPTIONS2, 14)[14].values, ['14', true, 'SRXL2 Air'])
const source = readFileSync(new URL('../html/src/pages/serial-panel.js', import.meta.url), 'utf8')
const ast = parseSync(source, {configFile: false, babelrc: false, parserOpts: {plugins: ['decorators', 'decoratorAutoAccessors']}})
const panel = ast.program.body.find(node => node.type === 'ClassDeclaration')
const method = name => panel.body.body.find(node => node.key?.name === name)
let saved, alerts = 0
const connections = readFileSync(new URL('../html/src/pages/connections-panel.js', import.meta.url), 'utf8')
const pwmMode = new Function('return ' + connections.match(/export const pwmModeFromConfig = (.*)/)[1])()
const run = (name, state, event = {preventDefault() {}}, elrs = {settings: {has_serial1_pins: true}}) => {
    const methods = [name, '_hasSecondarySerial', '_srxl2Selected'].map(method).map(node => source.slice(node.start, node.end))
    const fn = new Function('saveOptionsAndConfig', 'showAlert', 'elrsState', 'pwmModeFromConfig', 'PWM_MODE_SERIAL2RX', 'PWM_MODE_SERIAL2TX', 'PWM_MODE_SERIAL3RX', 'PWM_MODE_SERIAL3TX', `return ({${methods.join(',')}})`)
    Object.assign(state, fn(value => { saved = value }, () => { ++alerts }, elrs, pwmMode, 14, 15, 16, 17))
    return state[name](event)
}
const state = {serial1Protocol: 0, serial2Protocol: 0, isAirport: false, requestUpdate() {}}
run('_updateSerial2', state, {target: {value: '13'}})
assert.equal(state.serial2Protocol, 13)
assert.equal(run('_hasSerial2', state), true)
run('_saveSerial', state)
assert.equal(saved.config['serial-protocol'], 0)
assert.equal(saved.config['serial1-protocol'], 13)
saved = undefined
for (const primary of [11, 12]) {
    for (const secondary of [13, 14]) {
        state.serial1Protocol = primary
        state.serial2Protocol = secondary
        run('_saveSerial', state)
        assert.equal(saved, undefined, 'Only one SRXL2 port may own the bus')
    }
}
assert.equal(alerts, 4)
state.serial3Protocol = 1
state.serial2Protocol = 0
run('_saveSerial', state, undefined, {settings: {srxl2_uses_uart2: true}})
assert.equal(saved, undefined)
assert.equal(alerts, 5)
run('_saveSerial', state)
assert.equal(saved.config['serial2-protocol'], 1)
state.serial3Protocol = 0
assert.equal(saved.config['serial-protocol'], 12)
state.isAirport = true
state.serial1Protocol = 13
state.serial2Protocol = 13
run('_saveSerial', state)
assert.equal(saved.config['serial-protocol'], 0)
assert.equal(saved.config['serial1-protocol'], 13)
state.isAirport = false
state.serial1Protocol = 0
state.serial2Protocol = 1
run('_saveSerial', state)
assert.equal(saved.config['serial-protocol'], 0)
assert.equal(saved.config['serial1-protocol'], 1, 'Both stock CRSF interfaces remain selectable')
assert.equal(run('_hasSerial2', state, undefined, {
    settings: {has_serial1_pins: true},
    config: {'srxl2-supported': false, pwm: [{config: 0, features: 0}]}
}), true, 'Fixed secondary TX-only capability is independent of primary support or PWM selection')
assert.equal(run('_hasSerial2', state, undefined, {
    settings: {}, config: {'serial1-protocol': 0, pwm: [{config: 15 << 16, features: 64}]}
}), true, 'A selected PWM TX alone enables the secondary selector')
assert.equal(run('_hasSerial3', state, undefined, {
    settings: {}, config: {'serial2-protocol': 0, pwm: [{config: (1 << 24) | (1 << 16), features: 256}]}
}), true, 'The fifth mode bit enables Serial3 TX')
console.log('Serial option rendering/protocol ID checks passed')

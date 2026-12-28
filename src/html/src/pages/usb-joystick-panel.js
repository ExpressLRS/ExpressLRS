import {html, LitElement} from "lit"
import {customElement, state} from "lit/decorators.js"
import {elrsState, saveConfig} from "../utils/state.js"

const TYPE_NONE = 0
const TYPE_AXIS = 1
const TYPE_BUTTON = 2
const AXIS_NAMES = ['X', 'Y', 'Z', 'Rx', 'Ry', 'Rz', 'Slider', 'Dial']
const CHANNEL_COUNT = 16

@customElement('usb-joystick-panel')
class USBJoystickPanel extends LitElement {
    @state() accessor mappings = []

    createRenderRoot() {
        this.mappings = elrsState.config['usb-joystick'].map(this._decodeMapping)
        return this
    }

    render() {
        const buttonCount = this._buttonCount()
        const hasOutputs = this.mappings.some(mapping => mapping.type !== TYPE_NONE)
        const duplicateAxes = this._hasDuplicateAxes()
        return html`
            <div class="mui-panel mui--text-title">USB Joystick</div>
            <div class="mui-panel warning-bg">
                Changing the number of configured axes or buttons changes the USB descriptor. Unplug and reconnect the receiver before the PC will recognize the new layout.
            </div>
            <div class="mui-panel">
                <form @submit=${this._save}>
                    <table class="mui-table">
                        <thead>
                            <tr>
                                <th>Input</th>
                                <th>Type</th>
                                <th>Output</th>
                                <th class="mui--text-center">Invert</th>
                            </tr>
                        </thead>
                        <tbody>
                            ${this.mappings.map((mapping, channel) => this._renderMapping(mapping, channel))}
                        </tbody>
                    </table>
                    <div>Buttons: <b>${buttonCount}</b> / ${elrsState.settings.usb_joystick_button_count}</div>
                    ${!hasOutputs ? html`<div class="mui--text-danger">At least one axis or button is required.</div>` : ''}
                    ${duplicateAxes ? html`<div class="mui--text-danger">Each USB axis can be assigned only once.</div>` : ''}
                    ${buttonCount > elrsState.settings.usb_joystick_button_count ? html`<div class="mui--text-danger">The button mapping exceeds the ${elrsState.settings.usb_joystick_button_count}-button limit.</div>` : ''}
                    <button class="mui-btn mui-btn--small mui-btn--primary" type="submit"
                            ?disabled=${!this._isValid(buttonCount, hasOutputs, duplicateAxes) || !this._changed()}>
                        Save
                    </button>
                    <button class="mui-btn mui-btn--small mui--pull-right" type="button" @click=${this._reset}>
                        Reset to defaults
                    </button>
                </form>
            </div>
        `
    }

    _renderMapping(mapping, channel) {
        return html`
            <tr>
                <td class="mui--text-title">CH${channel + 1}</td>
                <td>
                    <div class="mui-select compact">
                        <select aria-label="CH${channel + 1} type"
                                @change=${event => this._setType(channel, Number(event.target.value))}>
                            ${['None', 'Axis', 'Button'].map((name, value) => html`
                                <option value=${value} ?selected=${mapping.type === value}>${name}</option>
                            `)}
                        </select>
                    </div>
                </td>
                <td>${mapping.type === TYPE_AXIS ? html`
                    <div class="mui-select compact">
                        <select aria-label="CH${channel + 1} axis"
                                @change=${event => this._setAxis(channel, Number(event.target.value))}>
                            ${AXIS_NAMES.map((name, axis) => html`
                                <option value=${axis}
                                        ?disabled=${this._axisUsedByOtherChannel(axis, channel)}
                                        ?selected=${mapping.axis === axis}>${name}</option>
                            `)}
                        </select>
                    </div>
                ` : mapping.type === TYPE_BUTTON ? html`
                    <div class="mui-textfield compact">
                        <input type="number" min="1" max="${elrsState.settings.usb_joystick_max_positions}"
                               aria-label="CH${channel + 1} positions"
                               .value=${mapping.positions}
                               @input=${event => this._setPositions(channel, Number(event.target.value))}>
                        <label>Positions</label>
                    </div>
                ` : html`-`}
                </td>
                <td class="mui--text-center">
                    <div class="mui-checkbox">
                        <input type="checkbox" aria-label="CH${channel + 1} inverted"
                               ?disabled=${mapping.type !== TYPE_AXIS}
                               ?checked=${mapping.inverted}
                               @change=${event => this._setInverted(channel, event.target.checked)}>
                    </div>
                </td>
            </tr>
        `
    }

    _decodeMapping = raw => ({
        type: raw & 3,
        axis: (raw >> 2) & 7,
        inverted: !!(raw & (1 << 5)),
        positions: ((raw >> 6) & 7) + 1
    })

    _encodeMapping(mapping) {
        if (mapping.type === TYPE_NONE) return 0
        if (mapping.type === TYPE_AXIS) {
            return TYPE_AXIS | (mapping.axis << 2) | ((mapping.inverted ? 1 : 0) << 5)
        }
        return TYPE_BUTTON | ((mapping.positions - 1) << 6)
    }

    _updateMapping(channel, changes) {
        this.mappings = this.mappings.map((mapping, index) => index === channel ? {...mapping, ...changes} : mapping)
    }

    _setType(channel, type) {
        if (type === TYPE_AXIS) {
            const axis = AXIS_NAMES.findIndex((_, index) => !this._axisUsedByOtherChannel(index, channel))
            this._updateMapping(channel, {type, axis: Math.max(0, axis)})
        } else if (type === TYPE_BUTTON) {
            this._updateMapping(channel, {type, positions: 1})
        } else {
            this._updateMapping(channel, {type: TYPE_NONE})
        }
    }

    _setAxis(channel, axis) {
        this._updateMapping(channel, {axis})
    }

    _setInverted(channel, inverted) {
        this._updateMapping(channel, {inverted})
    }

    _setPositions(channel, positions) {
        positions = Math.min(elrsState.settings.usb_joystick_max_positions, Math.max(1, positions || 1))
        this._updateMapping(channel, {positions})
    }

    _axisUsedByOtherChannel(axis, channel) {
        return this.mappings.some((mapping, index) => index !== channel && mapping.type === TYPE_AXIS && mapping.axis === axis)
    }

    _hasDuplicateAxes() {
        const axes = new Set()
        return this.mappings.some(mapping => {
            if (mapping.type !== TYPE_AXIS) return false
            if (axes.has(mapping.axis)) return true
            axes.add(mapping.axis)
            return false
        })
    }

    _buttonCount() {
        return this.mappings.reduce((count, mapping) => count + (mapping.type === TYPE_BUTTON ? mapping.positions : 0), 0)
    }

    _isValid(buttonCount = this._buttonCount(), hasOutputs = this.mappings.some(mapping => mapping.type !== TYPE_NONE), duplicateAxes = this._hasDuplicateAxes()) {
        return !duplicateAxes &&
            buttonCount <= elrsState.settings.usb_joystick_button_count &&
            hasOutputs
    }

    _changed() {
        return this.mappings.some((mapping, channel) =>
            this._encodeMapping(mapping) !== elrsState.config['usb-joystick'][channel])
    }

    _reset() {
        this.mappings = this._defaultMappings()
    }

    _defaultMappings() {
        return Array.from({length: CHANNEL_COUNT}, (_, channel) => ({
            type: channel < AXIS_NAMES.length ? TYPE_AXIS : TYPE_BUTTON,
            axis: channel < AXIS_NAMES.length ? channel : 0,
            inverted: false,
            positions: 1
        }))
    }

    _save(event) {
        event.preventDefault()
        if (!this._isValid()) return
        saveConfig({'usb-joystick': this.mappings.map(mapping => this._encodeMapping(mapping))}, () => {
            this.requestUpdate()
        })
    }
}

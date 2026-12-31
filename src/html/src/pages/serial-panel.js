import {html, LitElement} from "lit"
import {customElement, state} from "lit/decorators.js"
import {_renderOptions, _uintInput} from "../utils/libs.js"
import {elrsState, saveOptionsAndConfig} from "../utils/state.js"
import {
    PWM_MODE_SERIAL, PWM_MODE_SERIAL2RX, PWM_MODE_SERIAL2TX, PWM_MODE_SERIAL3RX, PWM_MODE_SERIAL3TX, pwmModeFromConfig
} from "./connections-panel.js"
import {SERIAL_OPTIONS1, SERIAL_OPTIONS2} from "../utils/globals.js"

@customElement('serial-panel')
class SerialPanel extends LitElement {

    PROTOCOL_FEETECH_STS = SERIAL_OPTIONS1.indexOf('Feetech STS')
    PROTOCOL_SERIAL1_FEETECH_STS = SERIAL_OPTIONS2.indexOf('Feetech STS')
    PROTOCOL_AIRPORT = SERIAL_OPTIONS1.length - 1

    @state() accessor serial1Protocol
    @state() accessor serial2Protocol
    @state() accessor serial3Protocol
    @state() accessor baudRate
    @state() accessor sbusFailsafe
    @state() accessor stsServoCount
    @state() accessor isAirport
    @state() accessor djiArmed

    createRenderRoot() {
        this.isAirport = elrsState.options['is-airport']
        this.serial1Protocol = this.isAirport ? this.PROTOCOL_AIRPORT : elrsState.config['serial-protocol']
        this.serial2Protocol = elrsState.config['serial1-protocol']
        this.serial3Protocol = elrsState.config['serial2-protocol']
        this.baudRate = elrsState.options['rcvr-uart-baud']
        this.sbusFailsafe = elrsState.config['sbus-failsafe']
        this.stsServoCount = elrsState.config['sts-servo-count'] ?? 1
        this.djiArmed = elrsState.options['dji-permanently-armed']
        this._saveSerial = this._saveSerial.bind(this)
        this._setSbusFailsafe = this._setSbusFailsafe.bind(this)
        return this
    }

    render() {
        return html`
            <div class="mui-panel mui--text-title">Serial/UART Options</div>
            ${this._hasSerial1() || this._hasSerial2() || this._hasSerial3() ? html`
            <div class="mui-panel">
                <p>Set the protocol(s) used to communicate with the flight controller or other external devices.</p>
                <form>
                    ${this._hasSerial1() ? html`
                    <div class="mui-select">
                        <select name='serial-protocol' @change=${this._updateSerial1}>
                            ${_renderOptions(SERIAL_OPTIONS1, this.serial1Protocol)}
                        </select>
                        <label>Serial 1 Protocol</label>
                    </div>
                    ` : ''}
                    ${this._hasSerial2() ? html`
                    <div class="mui-select">
                        <select name='serial1-protocol' @change=${this._updateSerial2}>
                            ${_renderOptions(SERIAL_OPTIONS2, this.serial2Protocol)}
                        </select>
                        <label>Serial 2 Protocol</label>
                    </div>
                    ` : ''}
                    ${this._hasSerial3() ? html`
                    <div class="mui-select">
                        <select name='serial2-protocol' @change=${this._updateSerial3}>
                            ${_renderOptions(SERIAL_OPTIONS2, this.serial3Protocol)}
                        </select>
                        <label>Serial 3 Protocol</label>
                    </div>
                    ` : ''}
                    ${this._displayBaudRate() ? html`
                    <div class="mui-textfield">
                        <input size='7' type='number'
                               @input=${(e) => this.baudRate = parseInt(e.target.value)}
                               .value="${this.baudRate}" />
                        <label>CRSF/Airport baud</label>
                    </div>
                    ` : ''}
                    ${this._stsSelected() ? html`
                    <div class="mui-textfield">
                        <input id="sts-servo-count" min="1" max="16" type='number' required
                               @input=${(e) => this.stsServoCount = Math.min(16, Math.max(1, parseInt(e.target.value) || 1))}
                               @keypress="${_uintInput}"
                               .value="${this.stsServoCount}" />
                        <label for="sts-servo-count">STS Servos (1 - 16)</label>
                    </div>
                    ` : ''}
                    ${this._sbusSelected() || this._stsSelected() ? html`
                    <div id="sbus-config">
                        <div class="mui--text-title">${this._stsSelected() && !this._sbusSelected() ? 'Serial Failsafe' : 'SBUS Failsafe'}</div>
                        Set the failsafe behaviour when a connection to the transmitter is lost:<br/>
                        <ul>
                            <li>"No Pulses" stops sending SBUS data (or disables Feetech STS servo torque)
                            </li>
                            <li>"Last Position" holds the last received channel positions
                            </li>
                        </ul>
                        <br/>
                        <div class="mui-select">
                            <select name='serial-failsafe'
                                    @change=${this._setSbusFailsafe}>
                                ${_renderOptions(['No Pulses', 'Last Position'], this.sbusFailsafe)}
                            </select>
                            <label>Failsafe Mode</label>
                        </div>
                    </div>
                    ` : ''}
                    ${this._displayPortSelected() ? html`
                    <div class="mui-checkbox">
                        <input id="dji" type='checkbox'
                               ?checked="${this.djiArmed}"
                               @change="${(e) => {this.djiArmed = e.target.checked}}"/>
                        <label for="dji">Permanently arm DJI air units</label>
                    </div>
                    ` : ''}
                    <button class="mui-btn mui-btn--small mui-btn--primary"
                            ?disabled="${!this.checkChanged()}"
                            @click="${this._saveSerial}"
                    >Save</button>
                </form>
            </div>
            `: html`
            <div class="mui-panel info-bg">
                ${this._canConfigureSerialOnPwm() || elrsState.settings.has_serial_pins ? 
                    html`This is a PWM receiver and none of the pins have been configured as serial IO pins.<br>
                    To enable serial IO, go to the <a href="#connections">connections</a> menu and configure one or more pins as Serial RX, Serial TX, Serial2 RX, Serial2 TX${elrsState.config['serial2-protocol'] !== undefined ? ', Serial3 RX, or Serial3 TX' : ''}.
                    ` : html`This receiver does not have any serial-capable PWM pins available.`
                }
            </div>
            `}
        `
    }

    _canConfigureSerialOnPwm() {
        if (!elrsState.config['pwm']) return false
        return elrsState.config.pwm.some((pwm) => (pwm.features & (3 | 96 | 384)) !== 0)
    }

    _hasSerial1() {
        // If theres no PWM pins then serial must be enabled
        if (!elrsState.config['pwm']) return true
        // If a PWM pin is defined as serial, then it should be enabled
        for(const pwm of elrsState.config.pwm) {
            const mode = pwmModeFromConfig(pwm.config)
            if (mode === PWM_MODE_SERIAL && (pwm.features & 3) !== 0)
                return true
        }
        // If any of the PWM pins are defined to support serial (but it's not selected) then disabled serial
        for(const pwm of elrsState.config.pwm) {
            if ((pwm.features & 3) !== 0)
                return false
        }
        // No PWM pins are defined as serial so use what the hardware dictates
        return !!elrsState.settings.has_serial_pins
    }

    _hasSecondarySerial(configKey, rxMode, txMode, featureMask) {
        if (elrsState.config[configKey] === undefined) return false
        if (!elrsState.config['pwm']) return true
        return elrsState.config.pwm.some((pwm) => {
            const mode = pwmModeFromConfig(pwm.config)
            return (mode === rxMode || mode === txMode) && (pwm.features & featureMask) !== 0
        })
    }

    _hasSerial2() {
        return this._hasSecondarySerial('serial1-protocol', PWM_MODE_SERIAL2RX, PWM_MODE_SERIAL2TX, 96)
    }

    _hasSerial3() {
        return this._hasSecondarySerial('serial2-protocol', PWM_MODE_SERIAL3RX, PWM_MODE_SERIAL3TX, 384)
    }

    _updateSerial1(e) {
        this.serial1Protocol = Number(e.target.value)
        this.isAirport = this.serial1Protocol === this.PROTOCOL_AIRPORT
        if (this.serial1Protocol === 0 || this.serial1Protocol === 1) {
            this.baudRate = 420000
            this.requestUpdate()
        }
    }

    _updateSerial2(e) {
        this.serial2Protocol = Number(e.target.value)
    }

    _updateSerial3(e) {
        this.serial3Protocol = Number(e.target.value)
    }

    // Serial2 and Serial3 use the same protocol list (SERIAL_OPTIONS2)
    _secondaryProtocolIs(...protocols) {
        return protocols.includes(this.serial2Protocol) || protocols.includes(this.serial3Protocol)
    }

    _setSbusFailsafe(e) {
        this.sbusFailsafe = Number(e.target.value)
    }

    _displayBaudRate() {
        return this.isAirport || this.serial1Protocol === 0 || this.serial1Protocol === 1 || this._secondaryProtocolIs(1, 2)
    }

    _sbusSelected() {
        return this.serial1Protocol === 2 || this.serial1Protocol === 3 || this._secondaryProtocolIs(3, 4)
    }

    _stsSelected() {
        return (!this.isAirport && this.serial1Protocol === this.PROTOCOL_FEETECH_STS) ||
            this._secondaryProtocolIs(this.PROTOCOL_SERIAL1_FEETECH_STS)
    }

    _displayPortSelected() {
        return this.serial1Protocol === 8 || this._secondaryProtocolIs(10)
    }

    _configChanged() {
        return (!this.isAirport && this.serial1Protocol !== elrsState.config['serial-protocol']) ||
            this.serial2Protocol !== elrsState.config['serial1-protocol'] ||
            this.serial3Protocol !== elrsState.config['serial2-protocol'] ||
            this.sbusFailsafe !== elrsState.config['sbus-failsafe'] ||
            this.stsServoCount !== (elrsState.config['sts-servo-count'] ?? 1)
    }

    _optionsChanged() {
        return this.isAirport !== elrsState.options['is-airport'] ||
            this.baudRate !== elrsState.options['rcvr-uart-baud'] ||
            this.djiArmed !== elrsState.options['dji-permanently-armed']
    }

    checkChanged() {
        return this._configChanged() || this._optionsChanged()
    }

    _saveSerial(e) {
        e.preventDefault()
        saveOptionsAndConfig({
                options: {
                    'is-airport': this.isAirport,
                    'rcvr-uart-baud': this.baudRate,
                    'dji-permanently-armed': this.djiArmed,
                },
                config: {
                    'serial-protocol': this.isAirport ? 0 : this.serial1Protocol,
                    'serial1-protocol': this.serial2Protocol,
                    ...(this.serial3Protocol !== undefined && {'serial2-protocol': this.serial3Protocol}),
                    'sbus-failsafe': this.sbusFailsafe,
                    'sts-servo-count': this.stsServoCount
                }
            },
            () => {this.requestUpdate()}
        )
    }
}

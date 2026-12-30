#if defined(Regulatory_Domain_EU_CE_2400)
// Keep the pending state and the radio callback atomic with respect to the timer ISR.
static void LbtSkippedTxDone(bool force = false)
{
  #if defined(PLATFORM_ESP32)
  portENTER_CRITICAL(&lbtPendingTxMux);
  #elif defined(PLATFORM_ESP8266)
  noInterrupts();
  #endif
  if (lbtPendingTx.take(micros(), force))
    Radio.TXdoneCallback();
  #if defined(PLATFORM_ESP32)
  portEXIT_CRITICAL(&lbtPendingTxMux);
  #elif defined(PLATFORM_ESP8266)
  interrupts();
  #endif
}

static void ICACHE_RAM_ATTR LbtSkippedTxDoneFromTimer()
{
  #if defined(PLATFORM_ESP32)
  portENTER_CRITICAL_ISR(&lbtPendingTxMux);
  #endif
  if (lbtPendingTx.take(0, true))
    Radio.TXdoneCallback();
  #if defined(PLATFORM_ESP32)
  portEXIT_CRITICAL_ISR(&lbtPendingTxMux);
  #endif
}
#endif

/*
 * Called as the TOCK timer ISR when there is a CRSF connection from the handset
 */
void ICACHE_RAM_ATTR timerCallback()
{
#if defined(Regulatory_Domain_EU_CE_2400)
  // Finish the previous slot before its nonce and telemetry state can change.
  LbtSkippedTxDoneFromTimer();
#endif
  /* If we are busy writing to EEPROM (committing config changes) then we just advance the nonces, i.e. no SPI traffic */
  if (commitInProgress)
  {
    nonceAdvance();
    return;
  }

  // Sync OpenTX to this point
  if (!(OtaNonce % ExpressLRS_currAirRate_Modparams->numOfSends))
  {
    handset->JustSentRFpacket();
  }

  // Do not transmit or advance FHSS/Nonce until in disconnected/connected state
  if (connectionState == awaitingModelId)
    return;

  // Tx Antenna Diversity
  if ((OtaNonce % ExpressLRS_currAirRate_Modparams->numOfSends == 0 || // Swicth with new packet data
      OtaNonce % ExpressLRS_currAirRate_Modparams->numOfSends == ExpressLRS_currAirRate_Modparams->numOfSends / 2) && // Swicth in the middle of DVDA sends
      TelemetryRcvPhase == ttrpTransmitting) // Only switch when transmitting.  A diversity rx will send tlm back on the best antenna.  So don't switch away from it.
  {
    switchDiversityAntennas();
  }

  // Nonce advances on every timer tick
  if (!InBindingMode)
    OtaNonce++;

  // If HandleTLM has started Receive mode, TLM packet reception should begin shortly
  // Skip transmitting on this slot
  if (TelemetryRcvPhase == ttrpPreReceiveGap)
  {
    TelemetryRcvPhase = ttrpExpectingTelem;
#if defined(Regulatory_Domain_EU_CE_2400)
    // Use downlink LQ for LBT success ratio instead for EU/CE reg domain
    linkStats.downlink_Link_quality = LBTSuccessCalc.getLQ();
#else
    linkStats.downlink_Link_quality = LqTQly.getLQ();
#endif
    LqTQly.inc();
    return;
  }
  else if (TelemetryRcvPhase == ttrpExpectingTelem && !LqTQly.currentIsSet())
  {
    // Indicate no telemetry packet received to the DP system
    DynamicPower_TelemetryUpdate(DYNPOWER_UPDATE_MISSED);
  }

  TelemetryRcvPhase = ttrpTransmitting;

  SendRCdataToRF();
}

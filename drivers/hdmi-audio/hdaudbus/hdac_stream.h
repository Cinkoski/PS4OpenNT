UINT16 hdac_format(PHDAC_STREAM stream);

void hdac_stream_start(PHDAC_STREAM stream);
void hdac_stream_stop(PHDAC_STREAM stream);
void hdac_stream_reset(PHDAC_STREAM stream);
void hdac_stream_setup(PHDAC_STREAM stream);

/* Diagnostics. The first three must be called with the interrupt lock held. */
void hdac_stream_diag_start(PHDAC_STREAM stream);
void hdac_stream_diag_interrupt(PHDAC_STREAM stream, UINT8 sd_status);
void hdac_stream_diag_stop(PHDAC_STREAM stream);
void hdac_stream_diag_dpc(PHDAC_STREAM stream);
EVT_WDF_WORKITEM hdac_stream_diag_report;

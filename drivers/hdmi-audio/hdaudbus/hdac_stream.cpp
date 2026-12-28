#include "driver.h"

void hdac_stream_start(PHDAC_STREAM stream) {
	hda_read32(stream->FdoContext, WALLCLK);

	/* enable SIE */
	hda_update32(stream->FdoContext, INTCTL, 1 << stream->idx, 1 << stream->idx);

	/* set stripe control */
	if (stream->stripe) {
		UINT8 stripe_ctl = 1;
		stream_update8(stream, SD_CTL_3B, SD_CTL_STRIPE_MASK,
			stripe_ctl);
	}

	/* set DMA start and interrupt mask */
	stream_update8(stream, SD_CTL, 0, SD_CTL_DMA_START | SD_INT_MASK);
	stream->running = TRUE;
}

void hdac_stream_clear(PHDAC_STREAM stream) {
	stream_update8(stream, SD_CTL, SD_CTL_DMA_START | SD_INT_MASK, 0);
	stream_write8(stream, SD_STS, SD_INT_MASK); /* to be sure */
	if (stream->stripe)
		stream_update8(stream, SD_CTL_3B, SD_CTL_STRIPE_MASK, 0);

	stream->running = FALSE;
}

void hdac_stream_stop(PHDAC_STREAM stream) {
	hdac_stream_clear(stream);

	/* disable SIE */
	hda_update32(stream->FdoContext, INTCTL, 1 << stream->idx, 0);
}

void hdac_stream_reset(PHDAC_STREAM stream) {
	hdac_stream_clear(stream);

	stream_update8(stream, SD_CTL, 0, SD_CTL_STREAM_RESET);
	KeStallExecutionProcessor(3);
	int timeout = 300;

	UCHAR val;
	do {
		val = stream_read8(stream, SD_CTL) & SD_CTL_STREAM_RESET;
		if (val)
			break;
	} while (--timeout);

	val &= ~SD_CTL_STREAM_RESET;
	stream_write8(stream, SD_CTL, val);
	KeStallExecutionProcessor(3);

	timeout = 300;
	/* waiting for hardware to report that the stream is out of reset */
	do {
		val = stream_read8(stream, SD_CTL) & SD_CTL_STREAM_RESET;
		if (!val)
			break;
	} while (--timeout);

	if (stream->posbuf)
		*stream->posbuf = 0;
}

UINT16 hdac_format(PHDAC_STREAM stream) {
	UINT16 format = 0;

	switch (stream->streamFormat.SampleRate) {
	case 8000:
		format = HDA_RATE(48, 1, 6);
		break;
	case 9600:
		format = HDA_RATE(48, 1, 5);
		break;
	case 11025:
		format = HDA_RATE(44, 1, 4);
		break;
	case 16000:
		format = HDA_RATE(48, 1, 3);
		break;
	case 22050:
		format = HDA_RATE(44, 1, 2);
		break;
	case 32000:
		format = HDA_RATE(48, 2, 3);
		break;
	case 44100:
		format = HDA_RATE(44, 1, 1);
		break;
	case 48000:
		format = HDA_RATE(48, 1, 1);
		break;
	case 88200:
		format = HDA_RATE(44, 2, 1);
		break;
	case 96000:
		format = HDA_RATE(48, 2, 1);
		break;
	case 176400:
		format = HDA_RATE(44, 4, 1);
		break;
	case 192000:
		format = HDA_RATE(48, 4, 1);
		break;
	case 384000:
		format = HDA_RATE(48, 8, 1);
		break;
	}

	{
		UINT16 channels = stream->streamFormat.NumberOfChannels;
		if (channels == 0 || channels > 8)
			return 0;
		format |= channels - 1;

		switch (stream->streamFormat.ValidBitsPerSample) {
		case 8:
			format |= AC_FMT_BITS_8;
			break;
		case 16:
			format |= AC_FMT_BITS_16;
			break;
		case 20:
			format |= AC_FMT_BITS_20;
			break;
		case 24:
			format |= AC_FMT_BITS_24;
			break;
		case 32:
			format |= AC_FMT_BITS_32;
			break;
		}
	}
	return format;
}

void hdac_stream_setup(PHDAC_STREAM stream) {
	/* make sure the run bit is zero for SD */
	hdac_stream_clear(stream);

	UINT val;
	/* program the stream_tag */
	val = stream_read32(stream, SD_CTL);
	val = (val & ~SD_CTL_STREAM_TAG_MASK) |
		(stream->streamTag << SD_CTL_STREAM_TAG_SHIFT);
	stream_write32(stream, SD_CTL, val);

	/* program the length of samples in cyclic buffer */
	stream_write32(stream, SD_CBL, stream->bufSz);

	/* program the stream format */
	/* this value needs to be the same as the one programmed */
	UINT16 format = hdac_format(stream);
	stream_write16(stream, SD_FORMAT, format);

	/* program the stream LVI (last valid index) of the BDL */
	stream_write16(stream, SD_LVI, stream->numBlocks - 1);

	/* program the BDL address */
	/* lower BDL address */
	PHYSICAL_ADDRESS bdlAddr = MmGetPhysicalAddress(stream->bdl);
	stream_write32(stream, SD_BDLPL, bdlAddr.LowPart);
	/* upper BDL address */
	stream_write32(stream, SD_BDLPU, bdlAddr.HighPart);

	//Enable position buffer (skip on AMD/ATI HDMI which uses LPIB)
	if (!hda_is_amd_hdmi(stream->FdoContext->venId, stream->FdoContext->devId) &&
		!(hda_read32(stream->FdoContext, DPLBASE) & HDA_DPLBASE_ENABLE)){
		PHYSICAL_ADDRESS posbufAddr = MmGetPhysicalAddress(stream->FdoContext->posbuf);
		hda_write32(stream->FdoContext, DPLBASE, posbufAddr.LowPart | HDA_DPLBASE_ENABLE);
	}

	/* set the interrupt enable bits in the descriptor control register */
	stream_update32(stream, SD_CTL, 0, SD_INT_MASK);

	stream->fifoSize = stream_read16(stream, SD_FIFOSIZE) + 1;
}

/*
 * Stream diagnostics.
 *
 * The interrupt handler only counts. A line on the PS4 UART is written by a
 * polling loop and takes several milliseconds, which is a large part of an
 * audio period, so all printing is left to a work item: neither the DPC nor
 * the thread that starts the stream waits for it.
 */

/* Shortest time between two anomaly lines of one stream, in 100 ns units */
#define HDAC_DIAG_LOG_INTERVAL (5ULL * 10 * 1000 * 1000)

/* DbgPrint uses a level that is masked by default. The error level is not. */
#define HdacDiagPrint(...) \
	DbgPrintEx(DPFLTR_IHVAUDIO_ID, DPFLTR_ERROR_LEVEL, "HDAUDBUS: " __VA_ARGS__)

static void hdac_stream_diag_sample(PHDAC_STREAM stream, PHDAC_STREAM_DIAG diag) {
	PFDO_CONTEXT fdoCtx = stream->FdoContext;
	ULONG_PTR sdOffset = (ULONG_PTR)(stream->sdAddr - fdoCtx->m_BAR0.Base.baseptr);

	diag->runTime = KeQueryPerformanceCounter(NULL).QuadPart - diag->startTime;
	diag->lpib = stream_read32(stream, SD_LPIB);
	/* Same condition as in HDA_GetLinkPositionRegister */
	if (sdOffset + HDA_REG_SD_LPIBA + sizeof(ULONG) <= fdoCtx->m_BAR0.Len)
		diag->lpibAlias = stream_read32(stream, SD_LPIBA);
	else
		diag->lpibAlias = 0xFFFFFFFF;
}

static UINT32 hdac_stream_expected_interval(PHDAC_STREAM stream) {
	UINT64 bytesPerSecond = (UINT64)stream->streamFormat.SampleRate *
		stream->streamFormat.NumberOfChannels *
		(stream->streamFormat.ContainerSize / 8);
	UINT32 interrupts = 0;

	for (UINT32 i = 0; stream->bdl && i < stream->numBlocks && i < HDA_MAX_BDL_ENTRIES; i++) {
		if (stream->bdl[i].ioc & 1)
			interrupts++;
	}
	if (!bytesPerSecond || !interrupts)
		return 0;
	return (UINT32)((UINT64)stream->bufSz * 1000000 / bytesPerSecond / interrupts);
}

void hdac_stream_diag_start(PHDAC_STREAM stream) {
	PHDAC_STREAM_DIAG diag = &stream->diag;
	UINT32 startCount = diag->startCount + 1;

	RtlZeroMemory(diag, sizeof(*diag));
	diag->startCount = startCount;
	diag->startTime = KeQueryPerformanceCounter(NULL).QuadPart;
	diag->expectedUs = hdac_stream_expected_interval(stream);
	hdac_stream_diag_sample(stream, diag);

	stream->diagRegs.gcap = hda_read16(stream->FdoContext, GCAP);
	stream->diagRegs.ctl = stream_read32(stream, SD_CTL) & 0xFFFFFF; /* the top byte is SD_STS */
	stream->diagRegs.cbl = stream_read32(stream, SD_CBL);
	stream->diagRegs.lvi = stream_read16(stream, SD_LVI);
	stream->diagRegs.fifoSize = stream_read16(stream, SD_FIFOSIZE);
	stream->diagRegs.format = stream_read16(stream, SD_FORMAT);

	stream->diagStarted = *diag;
	InterlockedOr(&stream->diagPending, HDAC_DIAG_START);
}

void hdac_stream_diag_interrupt(PHDAC_STREAM stream, UINT8 sd_status) {
	PHDAC_STREAM_DIAG diag = &stream->diag;

	if (sd_status & SD_INT_FIFO_ERR)
		diag->fifoErrors++;
	if (sd_status & SD_INT_DESC_ERR)
		diag->descErrors++;
	if (sd_status & SD_INT_COMPLETE) {
		LONGLONG now = KeQueryPerformanceCounter(NULL).QuadPart;

		if (diag->completions && now - diag->lastCompletion > diag->maxInterval)
			diag->maxInterval = now - diag->lastCompletion;
		if (!diag->completions)
			diag->firstCompletion = now;
		diag->lastCompletion = now;
		diag->completions++;
	}
}

void hdac_stream_diag_stop(PHDAC_STREAM stream) {
	hdac_stream_diag_sample(stream, &stream->diag);
	stream->diagStopped = stream->diag;
	InterlockedOr(&stream->diagPending, HDAC_DIAG_STOP);
}

static LONGLONG hdac_ticks_to_us(LONGLONG ticks) {
	LARGE_INTEGER frequency;

	KeQueryPerformanceCounter(&frequency);
	return ticks / frequency.QuadPart * 1000000 + ticks % frequency.QuadPart * 1000000 / frequency.QuadPart;
}

/* Asks for a line when the stream has new errors or a new longest interval
 * that is well above the nominal one. A healthy stream prints nothing here.
 * The counters are read without the lock: a stale value only delays the line
 * until the next DPC. */
void hdac_stream_diag_dpc(PHDAC_STREAM stream) {
	UINT32 errors = stream->diag.fifoErrors + stream->diag.descErrors;
	LONGLONG interval = stream->diag.maxInterval;
	ULONGLONG now = KeQueryInterruptTime();

	if (stream->diagLoggedStart != stream->diag.startCount) {
		stream->diagLoggedStart = stream->diag.startCount;
		stream->diagLoggedErrors = 0;
		stream->diagLoggedInterval = 0;
	}
	if (now < stream->diagNextLog)
		return;
	if (errors == stream->diagLoggedErrors &&
		(interval <= stream->diagLoggedInterval || !stream->diag.expectedUs ||
		hdac_ticks_to_us(interval) <= stream->diag.expectedUs + stream->diag.expectedUs / 2))
		return;

	stream->diagLoggedErrors = errors;
	stream->diagLoggedInterval = interval;
	stream->diagNextLog = now + HDAC_DIAG_LOG_INTERVAL;
	InterlockedOr(&stream->diagPending, HDAC_DIAG_ANOMALY);
	WdfWorkItemEnqueue(stream->FdoContext->StreamDiagWorkItem);
}

static void hdac_stream_diag_print(PHDAC_STREAM stream, const char* what, PHDAC_STREAM_DIAG diag) {
	UINT32 firstUs = 0, averageNs = 0;

	/* The average leaves out the start delay, so it shows the real audio clock */
	if (diag->completions)
		firstUs = (UINT32)hdac_ticks_to_us(diag->firstCompletion - diag->startTime);
	if (diag->completions > 1)
		averageNs = (UINT32)(hdac_ticks_to_us(diag->lastCompletion - diag->firstCompletion) * 1000 / (diag->completions - 1));

	HdacDiagPrint("sd%u %s #%u run=%ums BCIS=%u FIFOE=%u DESE=%u first=%uus avg=%uns maxgap=%uus nominal=%uus LPIB=0x%x LPIBA=0x%x\n",
		stream->idx, what, diag->startCount, (UINT32)(hdac_ticks_to_us(diag->runTime) / 1000),
		diag->completions, diag->fifoErrors, diag->descErrors, firstUs, averageNs, (UINT32)hdac_ticks_to_us(diag->maxInterval), diag->expectedUs, diag->lpib, diag->lpibAlias);
}

void
NTAPI
hdac_stream_diag_report(WDFWORKITEM WorkItem) {
	PFDO_CONTEXT fdoCtx = Fdo_GetContext(WdfWorkItemGetParentObject(WorkItem));

	for (UINT32 i = 0; fdoCtx->streams && i < fdoCtx->numStreams; i++) {
		PHDAC_STREAM stream = &fdoCtx->streams[i];
		HDAC_STREAM_DIAG started, current, stopped;
		HDAC_STREAM_REGS regs;
		LONG pending = InterlockedExchange(&stream->diagPending, 0);

		if (!pending)
			continue;

		WdfInterruptAcquireLock(fdoCtx->Interrupt);
		started = stream->diagStarted;
		current = stream->diag;
		stopped = stream->diagStopped;
		regs = stream->diagRegs;
		if (stream->running)
			hdac_stream_diag_sample(stream, &current);
		WdfInterruptReleaseLock(fdoCtx->Interrupt);

		/* A stop that was followed by a new start comes first */
		if ((pending & HDAC_DIAG_STOP) && stopped.startCount != started.startCount) {
			hdac_stream_diag_print(stream, "stop", &stopped);
			pending &= ~HDAC_DIAG_STOP;
		}
		if (pending & HDAC_DIAG_START) {
			HdacDiagPrint("sd%u start #%u BAR0len=0x%x GCAP=0x%04x FIFOSIZE=0x%x SD_CTL=0x%06x SD_FORMAT=0x%04x CBL=%u LVI=%u LPIB=0x%x LPIBA=0x%x\n",
				stream->idx, started.startCount, (UINT32)fdoCtx->m_BAR0.Len, regs.gcap, regs.fifoSize,
				regs.ctl, regs.format, regs.cbl, regs.lvi, started.lpib, started.lpibAlias);
		}
		if ((pending & HDAC_DIAG_ANOMALY) && !(pending & HDAC_DIAG_STOP))
			hdac_stream_diag_print(stream, "anomaly", &current);
		if (pending & HDAC_DIAG_STOP)
			hdac_stream_diag_print(stream, "stop", &stopped);
	}
}

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

from pathlib import Path
import unittest


HERE = Path(__file__).resolve().parent
HARDWARE = HERE.parents[1] / "hardware" / "ps4-lan"
SOURCE = (HARDWARE / "ps4gpu-qualification.c").read_text(encoding="utf-8")
BUILD = (HARDWARE / "build-ps4gpu-qualification.sh").read_text(encoding="utf-8")


class QualificationProbeTest(unittest.TestCase):
    def test_memory_matrix_is_complete(self):
        self.assertRegex(
            SOURCE,
            r"MemorySizes\[\]\s*=\s*\{[^}]*4 \* 1024[^}]*64 \* 1024"
            r"[^}]*1024 \* 1024[^}]*64 \* 1024 \* 1024",
        )
        for marker in (
            "D3D11DeviceContext_Map",
            "D3D11DeviceContext_Unmap",
            "D3D11DeviceContext_CopyResource",
            "gpuva_internal=1",
            "GPU_MEMORY_LIFECYCLE allocations=%u allocations_freed=%u",
        ):
            self.assertIn(marker, SOURCE)

    def test_submission_matrix_is_complete(self):
        self.assertRegex(SOURCE, r"CommandCounts\[\]\s*=\s*\{1,\s*10,\s*100,\s*1000\}")
        self.assertIn("static const UINT Contexts[] = {1, 4}", SOURCE)
        self.assertIn("ID3D11DeviceContext_FinishCommandList", SOURCE)
        self.assertIn("ID3D11DeviceContext_ExecuteCommandList", SOURCE)
        self.assertIn("submission_to_completion_us", SOURCE)
        self.assertIn("WithOperation == FALSE", SOURCE)
        self.assertIn("WithOperation != FALSE", SOURCE)

    def test_synchronization_and_timeout_are_exercised(self):
        for marker in (
            "ID3D11DeviceContext4_Signal",
            "ID3D11Fence_SetEventOnCompletion",
            "WaitForSingleObjectEx",
            "WAIT_TIMEOUT",
            "WAIT_IO_COMPLETION",
            "GPU_SYNC command_stream=",
        ):
            self.assertIn(marker, SOURCE)

    def test_execution_covers_alu_memory_scale_and_sustained_load(self):
        for marker in (
            "[numthreads(256,1,1)]",
            "integer_alu",
            "float_alu",
            "RWStructuredBuffer<uint>",
            "ID3D11DeviceContext_Dispatch",
            "GpuExecutionRound(Gpu, Shader, 4096, TRUE)",
            "GPU_EXECUTION_SUSTAINED",
            "CpuThread = CreateThread",
        ):
            self.assertIn(marker, SOURCE)

    def test_display_matrix_includes_rates_and_explicit_power_gap(self):
        for marker in (
            "Mode.dmPelsWidth == 1280",
            "Mode.dmPelsHeight == 720",
            "Mode.dmPelsWidth == 1920",
            "Mode.dmPelsHeight == 1080",
            "Have720p30",
            "Have720p60",
            "Have1080p30",
            "Have1080p60",
            "D3DKMTWaitForVerticalBlankEvent",
            "suspend_resume=unsupported",
        ):
            self.assertIn(marker, SOURCE)

    def test_stability_and_hang_boundary_are_explicit(self):
        self.assertIn("Index < 10", SOURCE)
        self.assertIn("device_create_destroy=10", SOURCE)
        self.assertIn("GpuRecoverDevice()", SOURCE)
        self.assertIn("hang_injection=unsupported", SOURCE)
        self.assertNotIn("SetSuspendState", SOURCE)

    def test_probe_is_app_local_and_buildable_by_repository_script(self):
        self.assertIn('GetModuleHandleW(L"ps4d3d11.dll")', SOURCE)
        self.assertIn("GPU_QUALIFICATION profile=", SOURCE)
        self.assertIn("ps4gpu-qualification.c", BUILD)
        self.assertIn("libd3d11.dir/libd3d11.a", BUILD)


if __name__ == "__main__":
    unittest.main()

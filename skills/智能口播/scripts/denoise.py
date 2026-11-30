"""人声音轨降噪（STFT 频域，纯 Python 实现）。

逐行移植 LiveMix/src/media/AudioDenoiser.cpp：
  STFT(1024/256, periodic Hann)
  → 按帧能量挑最安静 18% 的帧估计噪声功率谱（跳过数字静音帧）
  → decision-directed 先验 SNR + Wiener 增益 + 快起慢落平滑
  → ISTFT 重叠相加（窗平方和归一化）。

降噪默认关闭（与客户端一致）。开启后处理整段人声，长视频会明显耗时；
结果按「输入指纹 + 强度」缓存，重复包装不会重复计算。
"""

from __future__ import annotations

import array
import cmath
import math
from typing import List, Sequence

TWO_PI = 2.0 * math.pi
ALPHA = 0.98


class _Fft:
    def __init__(self, n: int) -> None:
        self.n = n
        self.rev = [0] * n
        level = 0
        while (1 << level) < n:
            level += 1
        for index in range(n):
            reversed_bits = 0
            for bit in range(level):
                if index & (1 << bit):
                    reversed_bits |= 1 << (level - 1 - bit)
            self.rev[index] = reversed_bits
        self.tw = [
            cmath.exp(complex(0.0, -TWO_PI * index / n))
            for index in range(n // 2)
        ]

    def forward(self, a: List[complex]) -> None:
        self._transform(a, False)

    def inverse(self, a: List[complex]) -> None:
        self._transform(a, True)
        inverse_n = 1.0 / self.n
        for index in range(self.n):
            a[index] *= inverse_n

    def _transform(self, a: List[complex], inverse: bool) -> None:
        n = self.n
        rev = self.rev
        tw = self.tw
        for index in range(n):
            target = rev[index]
            if index < target:
                a[index], a[target] = a[target], a[index]
        length = 2
        while length <= n:
            half = length // 2
            step = n // length
            for start in range(0, n, length):
                for offset in range(half):
                    w = tw[offset * step]
                    if inverse:
                        w = w.conjugate()
                    u = a[start + offset]
                    v = a[start + offset + half] * w
                    a[start + offset] = u + v
                    a[start + offset + half] = u - v
            length <<= 1


class _ChannelDenoiser:
    def __init__(self, strength: float, nfft: int, hop: int,
                 quiet_frac: float, samples: Sequence[float]) -> None:
        self.strength = max(0.0, min(1.0, strength))
        self.nfft = nfft
        self.hop = hop
        self.bins = nfft // 2 + 1
        self.fft = _Fft(nfft)
        self.window = [
            0.5 - 0.5 * math.cos(TWO_PI * i / nfft) for i in range(nfft)
        ]
        self.raw_gain = [1.0] * self.bins
        self.smooth_gain = [1.0] * self.bins
        self.previous_gain_squared = [0.0] * self.bins
        self.previous_gamma = [1.0] * self.bins
        self.noise = [1e-12] * self.bins
        self.oversubtraction = 0.8 + 2.6 * self.strength
        floor_db = 12.0 + 16.0 * self.strength
        self.gain_floor = math.pow(10.0, -floor_db / 20.0)
        self.quiet_frac = max(0.0, min(1.0, quiet_frac))
        self.frames = len(samples)
        # 两端各补一帧 nfft，再额外补一帧长度，保证 ISTFT 尾部完整。
        # 用 array('f') 紧凑存储整段样本；纯 Python 长音频也不会占满内存。
        pad = nfft
        self.pad = pad
        padded = array.array("f", [0.0]) * pad
        padded.extend(samples)
        padded.extend(array.array("f", [0.0]) * (pad + nfft))
        self.padded = padded
        total = pad + self.frames + pad + nfft
        self.frame_count = (total - nfft) // hop + 1 if total >= nfft else 0

    def _fill_frame(self, frame: int) -> List[complex]:
        position = frame * self.hop
        padded = self.padded
        window = self.window
        return [
            complex(padded[position + index] * window[index], 0.0)
            for index in range(self.nfft)
        ]

    def run(self) -> array.array:
        if self.frame_count <= 0:
            return array.array("f", [0.0]) * self.frames
        nfft = self.nfft
        hop = self.hop
        bins = self.bins

        # 第一遍：逐帧总能量。
        energies = [0.0] * self.frame_count
        for frame in range(self.frame_count):
            spectrum = self._fill_frame(frame)
            self.fft.forward(spectrum)
            energies[frame] = sum(
                spectrum[bin_index].real * spectrum[bin_index].real
                + spectrum[bin_index].imag * spectrum[bin_index].imag
                for bin_index in range(bins)
            )

        candidates = [
            frame for frame in range(self.frame_count) if energies[frame] > 0.0
        ]
        raw_noise = [0.0] * bins
        if candidates:
            quiet_frames = int(len(candidates) * self.quiet_frac)
            if quiet_frames < 1:
                quiet_frames = 1
            if quiet_frames > len(candidates):
                quiet_frames = len(candidates)
            candidates.sort(key=lambda frame: energies[frame])
            selected = set(candidates[:quiet_frames])
            accumulated = [0.0] * bins
            for frame in range(self.frame_count):
                if frame not in selected:
                    continue
                spectrum = self._fill_frame(frame)
                self.fft.forward(spectrum)
                for bin_index in range(bins):
                    value = spectrum[bin_index]
                    accumulated[bin_index] += (
                        value.real * value.real + value.imag * value.imag
                    )
            for bin_index in range(bins):
                raw_noise[bin_index] = (
                    accumulated[bin_index] / float(quiet_frames) * 1.15
                )
        for bin_index in range(bins):
            left = bin_index - 1 if bin_index > 0 else 0
            right = bin_index + 1 if bin_index + 1 < bins else bins - 1
            value = (
                0.25 * raw_noise[left]
                + 0.5 * raw_noise[bin_index]
                + 0.25 * raw_noise[right]
            )
            self.noise[bin_index] = max(value, 1e-12)

        # 第二遍：加增益 + 重叠相加。
        accumulator = [0.0] * nfft
        window_square_sum = [0.0] * nfft
        output = array.array("f", [0.0]) * self.frames
        next_output = 0

        def flush_until(end: int) -> None:
            nonlocal next_output
            while next_output < end:
                slot = next_output % nfft
                index = next_output - self.pad
                if 0 <= index < self.frames:
                    weight = window_square_sum[slot]
                    output[index] = (
                        accumulator[slot] / weight if weight > 1e-9 else 0.0
                    )
                accumulator[slot] = 0.0
                window_square_sum[slot] = 0.0
                next_output += 1

        for frame in range(self.frame_count):
            spectrum = self._fill_frame(frame)
            self.fft.forward(spectrum)
            self._apply_gain(spectrum)
            self.fft.inverse(spectrum)
            position = frame * hop
            for index in range(nfft):
                slot = (position + index) % nfft
                accumulator[slot] += spectrum[index].real * self.window[index]
                window_square_sum[slot] += self.window[index] * self.window[index]
            flush_until((frame + 1) * hop)
        total = self.pad + self.frames + self.pad + nfft
        flush_until(total)
        return output

    def _apply_gain(self, spectrum: List[complex]) -> None:
        bins = self.bins
        for bin_index in range(bins):
            value = spectrum[bin_index]
            power = value.real * value.real + value.imag * value.imag
            gamma = power / (self.noise[bin_index] + 1e-12)
            posterior = max(gamma - self.oversubtraction, 1e-6)
            prior = (
                ALPHA * self.previous_gain_squared[bin_index]
                * self.previous_gamma[bin_index]
                + (1.0 - ALPHA) * max(posterior - 1.0, 0.0)
            )
            gain = prior / (1.0 + prior)
            if gain < self.gain_floor:
                gain = self.gain_floor
            self.raw_gain[bin_index] = gain
            self.previous_gamma[bin_index] = gamma

        for bin_index in range(bins):
            left = bin_index - 1 if bin_index > 0 else 0
            right = bin_index + 1 if bin_index + 1 < bins else bins - 1
            smoothed = (
                0.25 * self.raw_gain[left]
                + 0.5 * self.raw_gain[bin_index]
                + 0.25 * self.raw_gain[right]
            )
            current = self.smooth_gain[bin_index]
            if smoothed > current:
                current = smoothed
            else:
                current = 0.55 * current + 0.45 * smoothed
            self.smooth_gain[bin_index] = current
            self.previous_gain_squared[bin_index] = current * current
            spectrum[bin_index] *= current

        # 共轭对称，保证 ISTFT 输出为实数。
        for bin_index in range(1, self.nfft // 2):
            spectrum[self.nfft - bin_index] = spectrum[bin_index].conjugate()
        spectrum[0] = complex(spectrum[0].real, 0.0)
        spectrum[self.nfft // 2] = complex(
            spectrum[self.nfft // 2].real, 0.0
        )


def process(samples: Sequence[float], frames: int, channels: int,
            strength: float) -> array.array:
    """对交错 f32 PCM 逐声道降噪，返回同长度交错数据。"""
    if not samples or frames <= 0 or channels <= 0:
        raise ValueError("降噪输入为空。")
    output = array.array("f", [0.0]) * (frames * channels)
    for channel in range(channels):
        channel_samples = samples[channel::channels]
        if len(channel_samples) != frames:
            channel_samples = channel_samples[:frames]
        denoiser = _ChannelDenoiser(strength, 1024, 256, 0.18, channel_samples)
        processed = denoiser.run()
        for index, value in enumerate(processed):
            output[index * channels + channel] = value
    return output

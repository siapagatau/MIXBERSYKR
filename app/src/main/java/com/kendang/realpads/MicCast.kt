package com.kendang.realpads

import kotlin.math.roundToInt

// ---------------------------------------------------------------------------------------------------------------------
// PENEBAL v3 (v1.21): suara mic "bulat, berisi, jelas, menyatu" ala streamer (mesin native: cpp/MicCast.h). Dua jalur dari SATU mic
// dijumlahkan TANPA delay (bukan dobel / gema): suara asli + "mic badan" (pita 90-520 Hz dikompres keras + dihangatkan), lalu satu
// kompresor lembut "perekat" di hasil campuran supaya terdengar satu suara.
//
//   ISI     0..1   seberapa banyak "mic badan" dicampur + EQ dada halus (rak 150 Hz +3 dB, bukit 250 Hz +2 dB).
//   HANGAT  0..1   kehangatan jalur badan: saturasi lembut asimetris (harmonik genap) + rak atas 7 kHz turun maks 2,5 dB.
//   BULAT   0..1   kompresor perekat di hasil campuran: rasio 1,6:1..3:1, puncak dibulatkan, makeup sampai +1,5 dB.
//
// KUNCI LAMA DIPERTAHANKAN supaya pengaturan tersimpan, preset, strip channel dan skin yang sudah ada tidak rusak:
//   mcast.padat  = ISI,   mcast.hangat = HANGAT,   mcast.jernih = BULAT   (castPadat / castHangat / castJernih di ReverbSettings).
//
// Urutan di jalur mic: ... EQ mic -> NGUK + DENSITY -> [ISI + HANGAT + BULAT] -> STUDIO (limiter) -> KERAS + SILK -> ...
// ---------------------------------------------------------------------------------------------------------------------
object MicCast {
    const val TOGGLE = "mcast.toggle"
    const val PADAT = "mcast.padat"     // ISI
    const val HANGAT = "mcast.hangat"   // HANGAT
    const val JERNIH = "mcast.jernih"   // BULAT

    /** Nama baru untuk kunci lama (dipakai UI). */
    const val ISI = PADAT
    const val BULAT = JERNIH

    /** Urutan = urutan knob di panel klasik. */
    val VALUES: List<String> = listOf(ISI, HANGAT, BULAT)

    // Bawaan = preset PREMIUM (lihat MicPresets).
    val DEFAULTS: Map<String, Float> = mapOf(
        ISI to 0.60f,
        HANGAT to 0.35f,
        BULAT to 0.45f,
    )

    fun display(fn: String, k: Float): String {
        val v = k.coerceIn(0f, 1f)
        return when (fn) {
            ISI, HANGAT, BULAT -> "${(v * 100).roundToInt()}%"
            else -> ""
        }
    }

    fun push(s: ReverbSettings) {
        AudioEngine.nativeSetMicCast(
            s.castEnabled, s.castPadat.coerceIn(0f, 1f), s.castHangat.coerceIn(0f, 1f), s.castJernih.coerceIn(0f, 1f)
        )
    }
}

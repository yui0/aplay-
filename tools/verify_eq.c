/* Build with gcc -O1 -ffunction-sections -fdata-sections -I. tools/verify_eq.c -Wl,--gc-sections -lasound -lm */
#include <assert.h>
#define main player_main
#include "aplay+.c"
#undef main

int main(void)
{
    const int rates[] = {44100, 96000, 192000, 384000};
    for (unsigned r = 0; r < sizeof rates / sizeof *rates; r++) {
        OutRouter router = {0};
        router.channels = 2;
        router.sample_rate = rates[r];
        aplay_equalizer_reset();
        aplay_equalizer_set_enabled(1);
        float buf[1024] = {0};
        assert(outr_apply_equalizer(&router, buf, 512) == buf);
        aplay_equalizer_set_band(0, 6);
        double vin = 0, vout = 0;
        int rate = rates[r];
        for (int at = 0; at < 2*rate; at += 512) {
            int n = 2*rate - at < 512 ? 2*rate - at : 512;
            for (int i = 0; i < n; i++)
                buf[2*i] = (float)(0.1*sin(2*3.141592653589793*31.25*(at+i)/rate));
            const float *y = outr_apply_equalizer(&router, buf, n);
            for (int i = 0; i < n; i++) {
                assert(y[2*i+1] == 0);
                if (at+i < rate) continue;
                vin += (double)buf[2*i]*buf[2*i];
                vout += (double)y[2*i]*y[2*i];
            }
        }
        double gain = 10*log10(vout/vin);
        printf("%d Hz: %.9f dB\n",rate,gain);
        assert(fabs(gain - 6.0) < 1e-5);
        double tail = router.eq_z1[0];
        assert(tail != 0.0);
        aplay_equalizer_set_band(3, -3);
        assert(outr_equalizer_active(&router));
        assert(router.eq_z1[0] == tail);
        aplay_equalizer_set_band(3, 0);
        assert(outr_equalizer_active(&router));
        assert(router.eq_z1[0] == tail);
        outr_discard_queued(&router);
        assert(router.eq_z1[0] == 0.0 && router.eq_z2[0] == 0.0);
        aplay_equalizer_reset();
        assert(outr_apply_equalizer(&router, buf, 512) == buf);
        free(router.eq_scratch); free(router.eq_z1); free(router.eq_z2);
    }
}

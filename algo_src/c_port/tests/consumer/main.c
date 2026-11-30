/* 外部接入检查。只包含安装后的公开头文件，链接安装后的静态库或共享库。
   程序本身不做能谱计算，用于确认头文件、库文件与链接参数均已就绪。 */

#include <specpipe.h>
#include <stdio.h>

int main(void)
{
    sp_config_t cfg;
    sp_status_t st = sp_config_default(&cfg);
    if (st != SP_OK) return 1;
    sp_context_t *ctx = NULL;
    st = sp_context_create(&ctx, &cfg);
    if (st != SP_OK) return 1;
    printf("specpipe %s  道数 %d  道宽 %.2f keV  刻度状态 %s\n",
           SP_VERSION_STRING, cfg.n_channels, cfg.bin_keV,
           sp_context_calibration(ctx) ? "已装载" : "未装载");
    sp_context_free(ctx);
    return 0;
}

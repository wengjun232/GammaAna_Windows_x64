/* 统一调用入口与资源释放。刻度结果由上下文持有，response 只借用指针。 */

#include "sp_internal.h"

const char *sp_status_message(sp_status_t status)
{
    switch (status) {
    case SP_OK: return "成功";
    case SP_ERR_INVALID_ARG: return "参数无效";
    case SP_ERR_NO_MEMORY: return "内存不足";
    case SP_ERR_BAD_STATE: return "状态不正确";
    case SP_ERR_NOT_CONVERGED: return "未收敛";
    case SP_ERR_IO: return "文件读写失败";
    case SP_ERR_UNSUPPORTED: return "不支持的操作";
    case SP_ERR_NO_DATA: return "数据不足";
    default: return "未知错误";
    }
}

void sp_response_init(sp_response_t *r)
{
    if (!r) return;
    memset(r, 0, sizeof(*r));
    r->status = SP_OK;
    r->message = "";
}

sp_status_t sp_response_error(sp_response_t *r, sp_status_t code,
                              const char *message)
{
    if (!r) return code;
    r->status = code;
    r->message = message ? message : sp_status_message(code);
    return code;
}

sp_status_t sp_process(sp_module_t *module, const sp_request_t *request,
                       sp_response_t *response)
{
    if (!module || !request || !response) return SP_ERR_INVALID_ARG;
    sp_response_init(response);
    if (!module->process) return sp_response_error(response,
                                                   SP_ERR_BAD_STATE,
                                                   "模块没有处理函数");
    return module->process(module, request, response);
}

void sp_matrix_free(sp_matrix_t *matrix)
{
    if (!matrix) return;
    sp_free(matrix->col_ptr);
    sp_free(matrix->row_idx);
    sp_free(matrix->val);
    sp_free(matrix->row_ptr);
    sp_free(matrix->col_idx);
    sp_free(matrix->val_t);
    sp_free(matrix);
}

void sp_calibration_free(sp_calibration_t *calibration)
{
    if (!calibration) return;
    sp_matrix_free(calibration->response);
    sp_free(calibration);
}

void sp_peak_list_free(sp_peak_list_t *peaks)
{
    if (!peaks) return;
    sp_free(peaks->items);
    sp_free(peaks);
}

void sp_nuclide_list_free(sp_nuclide_list_t *nuclides)
{
    if (!nuclides) return;
    sp_free(nuclides->items);
    sp_free(nuclides->unexplained_peaks_keV);
    sp_free(nuclides->excluded_artifact_peaks_keV);
    sp_free(nuclides);
}

void sp_response_free(sp_response_t *response)
{
    if (!response) return;
    /* calibration 是上下文借出的只读视图，随 sp_context_free 释放。 */
    sp_peak_list_free(response->peaks);
    sp_free(response->deconvolved);
    sp_nuclide_list_free(response->nuclides);
    sp_response_init(response);
}

void sp_module_free(sp_module_t *module)
{
    if (!module) return;
    if (module->destroy) module->destroy(module);
    sp_free(module->state);
    sp_free(module);
}

/* R1's registration table still exposes these names in addition to the
 * SDK exports. Use the same transaction state as the CE entry points. */
s32 cellHttpGetResponseContentLength(CellHttpTransId id, u64* length)
{
    return cellHttpResponseGetContentLength(id, length);
}

s32 cellHttpGetStatusCode(CellHttpTransId id, s32* code)
{
    return cellHttpResponseGetStatusCode(id, code);
}

s32 cellHttpSetRequestContentLength(CellHttpTransId id, u64 length)
{
    return cellHttpRequestSetContentLength(id, length);
}

s32 cellHttpAddRequestHeader(CellHttpTransId id, const char* name, const char* value)
{
    s32 error;
    HttpTransSlot* t = http_slot(id, &error);
    if (!t) return error;
    if (!name || !value) return CELL_HTTP_ERROR_NO_BUFFER;
    if (t->request_sent) return CELL_HTTP_ERROR_ALREADY_SENT;
    const char* key = GUEST_PTR(name, const char*);
    const char* text = GUEST_PTR(value, const char*);
    return http_store_strings(&t->headers, NULL, key, strlen(key), text, strlen(text))
        ? CELL_OK : CELL_HTTP_ERROR_NO_MEMORY;
}

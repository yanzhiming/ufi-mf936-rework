// Navigation is restricted to the short-lived same-origin download ticket.
export const isStorageDownloadTicket = value => typeof value === 'string' && /^\/api\/sd\/file\?ticket=[0-9a-f]{64}$/.test(value)

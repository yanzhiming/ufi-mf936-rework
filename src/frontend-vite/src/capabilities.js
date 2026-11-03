/* MF936 B03: only expose capabilities confirmed by the current firmware/device. */
export const capabilities = Object.freeze({
  sms: false, // 原厂 goform 短信被固件拒绝；新后台经 AT 接口提供短信功能
  ussd: false,
  phonebook: false,
  stk: false,
  sd: false,
  dlna: false,
  apStation: false,
  fastboot: false,
  networkUnlock: false,
  tsw: false,
  atSms: true
})

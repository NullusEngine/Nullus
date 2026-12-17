/** Untrusted labels, source documents and logs cannot inject terminal controls. */
export function safeDisplay(value:unknown):string {
  return JSON.stringify(value,null,2).replace(/[^\x20-\x7e\r\n]/g,c=>`\\u${c.charCodeAt(0).toString(16).padStart(4,'0')}`);
}

// Digi Mac: ponte sicuro tra la pagina e il Mac per la cartella dei SysEx (Documenti/Digi Mac/SysEx).
const { contextBridge, ipcRenderer } = require('electron');
contextBridge.exposeInMainWorld('digimac', {
  syxDir: () => ipcRenderer.invoke('syx:dir'),
  syxSave: (name, bytes) => ipcRenderer.invoke('syx:save', name, bytes),
  syxList: () => ipcRenderer.invoke('syx:list'),
  syxRead: (dir, name) => ipcRenderer.invoke('syx:read', dir, name),
  syxReveal: () => ipcRenderer.invoke('syx:reveal')
});

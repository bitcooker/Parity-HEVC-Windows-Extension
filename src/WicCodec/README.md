# WicCodec

`ParityHeif.dll`: the in-process COM server registered as a WIC decoder. Contains the WRL
module (class factory, `DllGetClassObject`, `DllCanUnloadNow`, `DllRegisterServer`), the
decoder, frame and metadata reader classes, and the module definition file. Implemented
from phase 1.
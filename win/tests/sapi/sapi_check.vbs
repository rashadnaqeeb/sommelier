' SAPI through automation (late-bound IDispatch, as VB6 CreateObject and VBScript use it).
Option Explicit
On Error Resume Next
Dim v, voices, i, t, ms, fs, n, s, d

Sub Report(label)
  If Err.Number = 0 Then
    WScript.Echo Left(label & String(44, " "), 44) & " ok"
  Else
    WScript.Echo Left(label & String(44, " "), 44) & " FAIL (" & Hex(Err.Number) & " " & Err.Description & ")"
  End If
  Err.Clear
End Sub

Set v = CreateObject("SAPI.SpVoice") : Report "CreateObject SAPI.SpVoice"
Set voices = v.GetVoices() : Report "GetVoices"
n = voices.Count : Report "  .Count = " & n
For i = 0 To n - 1
  s = voices.Item(i).GetDescription() : Report "  Item(" & i & ").GetDescription = " & s
Next
s = v.Voice.GetDescription() : Report "Voice.GetDescription = " & s
Set v.Voice = voices.Item(0) : Report "Set Voice = Item(0)"
t = Timer : v.Speak "automation synchronous" : Report "Speak sync (" & Round((Timer - t) * 1000) & " ms)"
t = Timer : v.Speak "automation asynchronous", 1 : Report "Speak SVSFlagsAsync (" & Round((Timer - t) * 1000) & " ms)"
v.WaitUntilDone 5000 : Report "WaitUntilDone (" & Round((Timer - t) * 1000) & " ms)"
v.Speak "a long line for the purge test, about four seconds of tone", 1 : Report "Speak async long"
WScript.Sleep 300
t = Timer : v.Speak "", 2 : Report "Speak """", SVSFPurgeBeforeSpeak (" & Round((Timer - t) * 1000) & " ms)"
n = v.Status.RunningState : Report "Status.RunningState = " & n
n = v.Rate : Report "get Rate = " & n
v.Rate = 5 : Report "put Rate = 5"
n = v.Volume : Report "get Volume = " & n
v.Volume = 40 : Report "put Volume = 40"
v.Speak "rate and volume", 0 : Report "Speak after rate/volume"
v.Rate = 0 : v.Volume = 100 : Err.Clear
' On the default output, SAPI hands back its audio device, whose format engines read (NVGT's older speech code).
Set d = v.AudioOutputStream : Report "get AudioOutputStream (default output)"
n = d.Format.Type : Report "  .Format.Type = " & n
n = d.Format.GetWaveFormatEx().SamplesPerSec : Report "  .Format.GetWaveFormatEx().SamplesPerSec = " & n
Set v.AudioOutputStream = d : Report "Set AudioOutputStream = that device"
v.Speak "back on the default output" : Report "Speak after setting it back"
Set ms = CreateObject("SAPI.SpMemoryStream") : Report "CreateObject SAPI.SpMemoryStream"
Set fs = CreateObject("SAPI.SpFileStream") : Report "CreateObject SAPI.SpFileStream"
fs.Open "C:\spike_vbs.wav", 3, False : Report "SpFileStream.Open"
Set v.AudioOutputStream = fs : Report "Set AudioOutputStream = file"
v.Speak "to a file" : Report "Speak to file"
fs.Close : Report "SpFileStream.Close"
Set v.AudioOutputStream = Nothing : Report "Set AudioOutputStream = Nothing"
Set ms = CreateObject("SAPI.SpMemoryStream") : Report "CreateObject SAPI.SpMemoryStream"
ms.Format.Type = 18 : Report "SpMemoryStream.Format.Type = SAFT16kHz16BitMono"
Set v.AudioOutputStream = ms : Report "Set AudioOutputStream = memory"
v.Speak "to memory" : Report "Speak to memory"
d = ms.GetData : Report "  GetData"   ' (Wine's VBScript cannot take UBound of a byte array; sapi_check.c counts them)
Set v.AudioOutputStream = Nothing : Err.Clear
v.EventInterests = 33790 : Report "put EventInterests"
v.Speak "<silence msec=""100""/>sapi xml", 8 : Report "Speak SAPI XML (SVSFIsXML)"
v.Speak "<speak version=""1.0"" xmlns=""http://www.w3.org/2001/10/synthesis"" xml:lang=""en-US"">ssml</speak>", 8 : Report "Speak SSML (SVSFIsXML)"
' Events: Wine's WScript.CreateObject cannot connect them (it ignores the prefix); sapi_check.c checks them.
WScript.Echo "end"

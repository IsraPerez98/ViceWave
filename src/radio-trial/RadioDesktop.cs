using System;
using System.Diagnostics;
using System.IO;
using System.IO.MemoryMappedFiles;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using Windows.Media.Control;
using Windows.Foundation;

internal static class RadioDesktop {
    const int Magic=0x53505231;
    const int Size=416;
    const int TextBytes=192;
    const int TrackOffset=32;
    const int ArtistOffset=224;
    static readonly object logLock=new object();
    static StreamWriter log;

    [DllImport("kernel32.dll")] static extern ulong GetTickCount64();

    static void Note(string message) {
        lock(logLock) {
            if(log!=null)log.WriteLine(DateTime.Now.ToString("HH:mm:ss.fff")+" "+message);
        }
    }

    static bool PlayingStation(MemoryMappedViewAccessor view, ulong now) {
        ulong tick=view.ReadUInt64(8);
        return view.ReadInt32(4)==1 && tick!=0 && tick<=now && now-tick<3000;
    }

    static void WriteText(MemoryMappedViewAccessor view,int offset,int lengthOffset,string value) {
        var raw=new byte[TextBytes];
        var chars=(value??"").ToCharArray();
        int consumed, bytes;
        bool complete;
        Encoding.UTF8.GetEncoder().Convert(chars,0,chars.Length,raw,0,TextBytes-1,true,
                                           out consumed,out bytes,out complete);
        view.WriteArray(offset,raw,0,bytes+1);
        view.Write(lengthOffset,bytes);
    }

    static void Publish(MemoryMappedViewAccessor view,string title,string artist) {
        int sequence=view.ReadInt32(16);
        view.Write(16,sequence+1);
        Thread.MemoryBarrier();
        WriteText(view,TrackOffset,20,title);
        WriteText(view,ArtistOffset,24,artist);
        Thread.MemoryBarrier();
        view.Write(16,sequence+2);
    }

    // [AudioRouting] SourceApp from SpotifyRadio.ini: blank = any app (never the game), else one exe name.
    static string sourceApp;
    static string SourceApp() {
        if(sourceApp!=null)return sourceApp;
        sourceApp="";
        try {
            string file=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"SpotifyRadio.ini");
            bool section=false;
            foreach(var raw in File.ReadAllLines(file)) {
                var line=raw.Trim();
                if(line.StartsWith("["))section=String.Equals(line,"[AudioRouting]",StringComparison.OrdinalIgnoreCase);
                else if(section&&line.StartsWith("SourceApp=",StringComparison.OrdinalIgnoreCase))sourceApp=line.Substring(10).Trim();
            }
        } catch(Exception) {}
        return sourceApp;
    }
    // [Source] Mode=folder: the audio helper plays the files itself and writes the song, so this helper stays idle.
    static bool FolderMode() {
        try {
            string file=Path.Combine(AppDomain.CurrentDomain.BaseDirectory,"SpotifyRadio.ini");
            bool section=false;
            foreach(var raw in File.ReadAllLines(file)) {
                var line=raw.Trim();
                if(line.StartsWith("["))section=String.Equals(line,"[Source]",StringComparison.OrdinalIgnoreCase);
                else if(section&&line.StartsWith("Mode=",StringComparison.OrdinalIgnoreCase))
                    return String.Equals(line.Substring(5).Trim(),"folder",StringComparison.OrdinalIgnoreCase);
            }
        } catch(Exception) {}
        return false;
    }
    static bool GameSource(string id) {
        var low=(id??"").ToLowerInvariant();
        return low.Contains("larp")||low.Contains("vodka")||low.Contains("game_scarlett")||low.Contains("victory")||low.Contains("darner");
    }
    static bool AppSource(string id) {
        if(String.IsNullOrWhiteSpace(id)||GameSource(id))return false;
        string list=SourceApp();
        if(list.Length==0)return true;
        foreach(var item in list.Split(',')) {  // a list: "Spotify.exe, spotifast.exe"
            string want=item.Trim();
            if(want.Length==0)continue;
            if(String.Equals(want,"Spotify.exe",StringComparison.OrdinalIgnoreCase)) {
                if(SpotifyMetadataSource(id))return true;
                continue;
            }
            string bare=want.EndsWith(".exe",StringComparison.OrdinalIgnoreCase)?want.Substring(0,want.Length-4):want;
            if(id.IndexOf(bare,StringComparison.OrdinalIgnoreCase)>=0)return true;
        }
        return false;
    }

    static bool Spotify(GlobalSystemMediaTransportControlsSession session) {
        if(AppSource(session.SourceAppUserModelId))return true;
        string id=session.SourceAppUserModelId;
        return String.Equals(id,"Spotify",StringComparison.OrdinalIgnoreCase) ||
               String.Equals(id,"Spotify.exe",StringComparison.OrdinalIgnoreCase) ||
               id.StartsWith("SpotifyAB.SpotifyMusic_",StringComparison.OrdinalIgnoreCase) ||
               id.EndsWith(@"\Spotify.exe",StringComparison.OrdinalIgnoreCase);
    }

    // The pause flag is separate from the spatial audio and radio-selection state.
    static void WatchGamePause(MemoryMappedViewAccessor view, ManualResetEvent stop) {
        try {
            var request=GlobalSystemMediaTransportControlsSessionManager.RequestAsync().AsTask();
            if(!request.Wait(4000)) { Note("Spotify pause control initialization timed out.");return; }
            var manager=request.Result;
            GlobalSystemMediaTransportControlsSession owner=null;
            Task<bool> pendingPause=null;
            bool inMenu=false, sawPaused=false;
            int lastGameState=0;
            while(!stop.WaitOne(100)) {
                int gameState=view.ReadInt32(28);
                if(gameState!=lastGameState) {
                    Note(gameState==2 ? "Game pause/map opened." :
                         gameState==1 ? "Gameplay active." : "Game pause signal unavailable.");
                    lastGameState=gameState;
                }
                bool entered=gameState==2&&!inMenu;
                if(gameState!=0)inMenu=gameState==2;
                try {
                    if(pendingPause!=null) {
                        if(!pendingPause.IsCompleted)continue;
                        var completed=pendingPause;
                        pendingPause=null;
                        if(!completed.GetAwaiter().GetResult()) { owner=null;continue; }
                        Note("Spotify pause accepted.");
                    }

                    if(owner!=null) {
                        var current=manager.GetSessions().FirstOrDefault(Spotify);
                        if(!Object.Equals(current,owner)) { owner=null;continue; }
                        var status=owner.GetPlaybackInfo().PlaybackStatus;
                        if(status==GlobalSystemMediaTransportControlsSessionPlaybackStatus.Paused) {
                            sawPaused=true;
                            if(gameState==1) {
                                var resume=owner.TryPlayAsync().AsTask();
                                owner=null;
                                Note(resume.Wait(1000)&&resume.Result ? "Spotify resumed." :
                                                                       "Spotify resume was not confirmed.");
                            }
                        } else if(sawPaused || gameState==1) {
                            // A play/stop the user makes during the menu ends our ownership.
                            owner=null;
                        }
                        continue;
                    }

                    if(!entered)continue;
                    var session=manager.GetSessions().FirstOrDefault(Spotify);
                    if(session==null)continue;
                    var info=session.GetPlaybackInfo();
                    if(info.PlaybackStatus!=GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing||
                       !info.Controls.IsPauseEnabled)continue;
                    sawPaused=false;
                    pendingPause=session.TryPauseAsync().AsTask();
                    owner=session;
                } catch(Exception e) {
                    owner=null;
                    pendingPause=null;
                    Note("Spotify pause control failed: "+e.GetBaseException().Message);
                }
            }
        } catch(Exception e) { Note("Spotify pause control unavailable: "+e.GetBaseException().Message); }
    }

    static bool SpotifyMetadataSource(string id) {
        if(String.IsNullOrWhiteSpace(id))return false;
        int slash=id.LastIndexOfAny(new[]{'\\','/'});
        string app=id.Substring(slash+1);
        return String.Equals(app,"Spotify",StringComparison.OrdinalIgnoreCase) ||
               String.Equals(app,"Spotify.exe",StringComparison.OrdinalIgnoreCase) ||
               String.Equals(app,"Spotify.Spotify",StringComparison.OrdinalIgnoreCase) ||
               String.Equals(app,"SpotifyAB.SpotifyMusic",StringComparison.OrdinalIgnoreCase) ||
               app.StartsWith("SpotifyAB.SpotifyMusic_",StringComparison.OrdinalIgnoreCase) ||
               app.StartsWith("SpotifyAB.SpotifyMusic!",StringComparison.OrdinalIgnoreCase);
    }

    static int SessionPriority(GlobalSystemMediaTransportControlsSession session,
                               GlobalSystemMediaTransportControlsSession current) {
        int result=Object.Equals(session,current)?1:0;
        try {
            var status=session.GetPlaybackInfo().PlaybackStatus;
            if(status==GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing)return result+4;
            if(status==GlobalSystemMediaTransportControlsSessionPlaybackStatus.Paused)return result+2;
        } catch(Exception) {}
        return result;
    }

    static DateTimeOffset SessionUpdated(GlobalSystemMediaTransportControlsSession session) {
        try { return session.GetTimelineProperties().LastUpdatedTime; }
        catch(Exception) { return DateTimeOffset.MinValue; }
    }

    static string LogValue(string value) {
        value=value??"";
        return new string(value.Take(160).Select(ch=>Char.IsControl(ch)?' ':ch).ToArray());
    }

    static string SessionLabel(GlobalSystemMediaTransportControlsSession session) {
        if(session==null)return "(none)";
        string id=session.SourceAppUserModelId??"";
        return LogValue(id.Substring(id.LastIndexOfAny(new[]{'\\','/'})+1));
    }

    static void TrackWatcher(string name, ManualResetEvent stop) {
        try {
            using(var map=MemoryMappedFile.OpenExisting(name,MemoryMappedFileRights.ReadWrite))
            using(var view=map.CreateViewAccessor(0,Size,MemoryMappedFileAccess.ReadWrite))
            using(var changed=new AutoResetEvent(true)) {
                var request=GlobalSystemMediaTransportControlsSessionManager.RequestAsync().AsTask();
                if(!request.Wait(4000)) { Note("Spotify metadata initialization timed out.");return; }
                var manager=request.Result;
                GlobalSystemMediaTransportControlsSession observed=null;
                Note("GSMTC metadata manager ready.");
                int sessionEvents=0, mediaEvents=0, currentEvents=0;
                TypedEventHandler<GlobalSystemMediaTransportControlsSessionManager,SessionsChangedEventArgs> sessionsChanged =
                    (sender,args)=>{Interlocked.Increment(ref sessionEvents);Signal(changed);};
                TypedEventHandler<GlobalSystemMediaTransportControlsSession,MediaPropertiesChangedEventArgs> mediaChanged =
                    (sender,args)=>{Interlocked.Increment(ref mediaEvents);Signal(changed);};
                TypedEventHandler<GlobalSystemMediaTransportControlsSessionManager,CurrentSessionChangedEventArgs> currentChanged =
                    (sender,args)=>{Interlocked.Increment(ref currentEvents);Signal(changed);};
                string lastTitle=null, lastArtist=null;
                bool hadError=false, timedOut=false;
                string previousInventory=null;
                int wake;
                manager.SessionsChanged+=sessionsChanged;
                try {
                    manager.CurrentSessionChanged+=currentChanged;
                    var signals=new WaitHandle[]{stop,changed};
                    while((wake=WaitHandle.WaitAny(signals,2000))!=0) {
                        if(wake!=WaitHandle.WaitTimeout&&stop.WaitOne(150))break;
                        try {
                            int sessions=Interlocked.Exchange(ref sessionEvents,0);
                            int media=Interlocked.Exchange(ref mediaEvents,0);
                            int focus=Interlocked.Exchange(ref currentEvents,0);
                            var current=manager.GetCurrentSession();
                            var available=manager.GetSessions();
                            var candidates=available.Where(item=>AppSource(item.SourceAppUserModelId)).ToList();
                            if(current!=null&&AppSource(current.SourceAppUserModelId)&&!candidates.Contains(current))
                                candidates.Add(current);
                            var session=candidates.OrderByDescending(item=>SessionPriority(item,current))
                                .ThenByDescending(SessionUpdated).ThenByDescending(item=>Object.Equals(item,observed))
                                .FirstOrDefault();
                            string inventory=String.Format("total={0} spotify={1} current={2} candidates=[{3}] sources=[{4}]",
                                available.Count,candidates.Count,SessionLabel(current),
                                String.Join(", ",candidates.Select(SessionLabel)),
                                String.Join(", ",available.Take(12).Select(SessionLabel)));
                            if(inventory!=previousInventory||!Object.Equals(session,observed)) {
                                Note("GSMTC sessions "+inventory+" selected="+SessionLabel(session));
                                previousInventory=inventory;
                            }
                            if(!Object.Equals(session,observed)) {
                                if(observed!=null) {
                                    try { observed.MediaPropertiesChanged-=mediaChanged; }
                                    catch(Exception e) { Note("GSMTC unsubscribe failed: "+e.GetType().Name); }
                                }
                                observed=session;
                                if(observed!=null) {
                                    try { observed.MediaPropertiesChanged+=mediaChanged; }
                                    catch(Exception e) { Note("GSMTC subscribe failed; polling continues: "+e.GetType().Name); }
                                }
                            }
                            string title="",artist="";
                            if(observed!=null) {
                                using(var cancel=new CancellationTokenSource()) {
                                    var requestTrack=observed.TryGetMediaPropertiesAsync().AsTask(cancel.Token);
                                    if(!requestTrack.Wait(750)) {
                                        cancel.Cancel();
                                        if(!timedOut)Note("GSMTC metadata read timed out for "+SessionLabel(observed));
                                        timedOut=true;
                                        continue;
                                    }
                                    var track=requestTrack.Result;
                                    if(track==null)continue;
                                    title=track.Title??"";
                                    artist=track.Artist??"";
                                }
                            }
                            timedOut=false;
                            if(title!=lastTitle||artist!=lastArtist) {
                                Publish(view,title,artist);
                                Note(String.Format("GSMTC published seq={0} titleBytes={1} artistBytes={2} wake={3} sessionEvents={4} mediaEvents={5} currentEvents={6} app={7} title=<{8}> artist=<{9}>",
                                    view.ReadInt32(16),view.ReadInt32(20),view.ReadInt32(24),
                                    wake==WaitHandle.WaitTimeout?"poll":"signal",sessions,media,focus,
                                    SessionLabel(observed),LogValue(title),LogValue(artist)));
                                lastTitle=title;lastArtist=artist;
                            } else if(sessions!=0||media!=0) {
                                Note(String.Format("GSMTC metadata unchanged seq={0} sessionEvents={1} mediaEvents={2}",
                                    view.ReadInt32(16),sessions,media));
                            }
                            hadError=false;
                        } catch(Exception e) {
                            if(!hadError)Note("Spotify metadata read failed: "+e.GetBaseException().Message);
                            hadError=true;
                        }
                    }
                } finally {
                    manager.CurrentSessionChanged-=currentChanged;
                    manager.SessionsChanged-=sessionsChanged;
                    if(observed!=null)observed.MediaPropertiesChanged-=mediaChanged;
                }
            }
        } catch(Exception e) { Note("Spotify metadata unavailable: "+e.GetBaseException().Message); }
    }

    static void Signal(EventWaitHandle changed) {
        try { changed.Set(); }
        catch(ObjectDisposedException) { }
    }

    // The game executables the helper trusts beside its mods folder: LARP, and vodka, which loads the same mods.
    static bool IsGameExecutable(string executable) {
        string name = Path.GetFileName(executable);
        return String.Equals(name, "larp.exe", StringComparison.OrdinalIgnoreCase) ||
               String.Equals(name, "vodka.exe", StringComparison.OrdinalIgnoreCase);
    }

    static bool MatchesLarpLayout(string helperFolder, string executable) {
        var directory = Path.GetDirectoryName(Path.GetFullPath(executable));
        if (!IsGameExecutable(executable))
            return false;
        string mods = Path.GetFullPath(helperFolder).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        if (String.Equals(mods, Path.Combine(directory, "mods"), StringComparison.OrdinalIgnoreCase))
            return true;
        var parent = Directory.GetParent(directory);
        return parent != null && String.Equals(Path.GetFileName(directory), "bin", StringComparison.OrdinalIgnoreCase) &&
               String.Equals(mods, Path.Combine(parent.FullName, "mods"), StringComparison.OrdinalIgnoreCase);
    }

    static int SelfTest() {
        string root = Path.GetFullPath("Test LARP");
        string bin = Path.Combine(root, "bin");
        string executable = Path.Combine(bin, "larp.exe");
        if (!MatchesLarpLayout(Path.Combine(root, "mods"), executable) ||
            !MatchesLarpLayout(Path.Combine(bin, "mods") + Path.DirectorySeparatorChar, executable) ||
            !MatchesLarpLayout(Path.Combine(root, "mods"), Path.Combine(root, "larp.exe")) ||
            !MatchesLarpLayout(Path.Combine(root, "mods"), Path.Combine(root, "vodka.exe")) ||
            !MatchesLarpLayout(Path.Combine(bin, "mods"), Path.Combine(bin, "vodka.exe")) ||
            MatchesLarpLayout(Path.Combine(root, "other", "mods"), executable) ||
            MatchesLarpLayout(Path.Combine(bin, "mods"), Path.Combine(bin, "other.exe")) ||
            MatchesLarpLayout(Path.Combine(bin, "mods"), Path.Combine(root, "other", "bin", "larp.exe")))
            return 15;
        if(!SpotifyMetadataSource("SpotifyAB.SpotifyMusic_random!Spotify") ||
           !SpotifyMetadataSource(@"C:\Apps\Spotify.exe") ||
           !SpotifyMetadataSource("Spotify.Spotify") ||
           SpotifyMetadataSource("Browser.Spotify") || SpotifyMetadataSource(null))return 14;
        using(var map=MemoryMappedFile.CreateNew(null,Size))
        using(var view=map.CreateViewAccessor()) {
            view.Write(8,1000UL);
            view.Write(4,1);
            if(!PlayingStation(view,1050)||PlayingStation(view,4100))return 10;
            view.Write(4,0);
            if(PlayingStation(view,1050))return 11;
            Publish(view,"Canción ♪","Artista");
            int length=view.ReadInt32(20);
            var title=new byte[length+1];
            view.ReadArray(TrackOffset,title,0,title.Length);
            if(view.ReadInt32(16)!=2||view.ReadInt32(24)!=7||title[length]!=0||
                Encoding.UTF8.GetString(title,0,length)!="Canción ♪")return 12;
            Publish(view,new string('é',300),"");
            length=view.ReadInt32(20);
            title=new byte[length+1];
            view.ReadArray(TrackOffset,title,0,title.Length);
            if(length>=TextBytes||length%2!=0||title[length]!=0||view.ReadInt32(16)!=4)return 13;
        }
        return 0;
    }

    [MTAThread]
    static int Main(string[] args) {
        if(args.Length==1&&args[0]=="--self-test")return SelfTest();
        int pid;
        if(args.Length!=1||!Int32.TryParse(args[0],out pid)||pid<=0)return 2;
        string folder=AppDomain.CurrentDomain.BaseDirectory;
        string name=@"Local\LarpSpotifyRadio-"+pid;
        try {
            using(var game=Process.GetProcessById(pid)) {
                using(var output=new StreamWriter(Path.Combine(folder,"SpotifyRadioDesktop.log"),false)) {
                    log=output;
                    output.AutoFlush=true;
                    try {
                        if(!MatchesLarpLayout(folder,game.MainModule.FileName)) {
                            Note("Bridge rejected: SpotifyRadioMetadata.exe must be in mods beside larp.exe or in the installation root mods when larp.exe is in bin.");
                            return 3;
                        }
                        using(var map=MemoryMappedFile.OpenExisting(name,MemoryMappedFileRights.Read))
                        using(var view=map.CreateViewAccessor(0,Size,MemoryMappedFileAccess.Read)) {
                            if(view.ReadInt32(0)!=Magic) {
                                Note("Bridge rejected: unexpected shared memory signature.");
                                return 4;
                            }
                            Note("Connected to LARP native radio station.");
                            if(FolderMode()) {
                                Note("Folder music mode: the audio helper publishes the song. Waiting for LARP to exit.");
                                while(!game.WaitForExit(500)) {}
                                return 0;
                            }
                            var stop=new ManualResetEvent(false);
                            var metadata=new Thread(()=>TrackWatcher(name,stop));
                            metadata.IsBackground=true;
                            metadata.Start();
                            var pause=new Thread(()=>WatchGamePause(view,stop));
                            pause.IsBackground=true;
                            pause.Start();
                            try {
                                while(!game.WaitForExit(350)) {}
                                Note("LARP exited. Metadata watcher stopped.");
                            } finally {
                                stop.Set();
                                bool pauseStopped=pause.Join(1100);
                                if(metadata.Join(1000)&&pauseStopped)stop.Dispose();
                            }
                        }
                    } catch(Exception e) {
                        Note("Spotify helper stopped: "+e.GetBaseException().GetType().Name);
                        return 1;
                    } finally { lock(logLock){log=null;} }
                }
            }
            return 0;
        } catch(Exception e) {
            Note("Spotify helper stopped: "+e.GetBaseException().Message);
            return 1;
        }
    }
}

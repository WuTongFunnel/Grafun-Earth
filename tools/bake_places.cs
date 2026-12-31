using System;
using System.IO;
using System.IO.Compression;
using System.Text;
using System.Globalization;
public static class GFPlaceBake {
 const int Tiles=360*180, Levels=3;
 static bool CJK(string s){foreach(char c in s)if(c>=0x4e00&&c<=0x9fff)return true;return false;}
 static bool HanName(string s){if(s.Length==0)return false;bool h=false;foreach(char c in s){if(c>=0x3400&&c<=0x9fff)h=true;else if(c!=' '&&c!='·'&&c!='-'&&c!='（'&&c!='）'&&(c<'0'||c>'9'))return false;}return h;}
 static bool Latin(string s){foreach(char c in s)if(c>0x024f && c!='’'&&c!='–'&&c!='·')return false;return true;}
 static string Choose(string[] p) {
    string n=p[1], country=p[8];
    if(country=="CN"||country=="TW"||country=="HK"||country=="MO"){
      if(CJK(n))return n;
      string best=null;
      foreach(string a in p[3].Split(','))if(HanName(a)&&(best==null||a.Length<best.Length))best=a;
      if(best!=null)return best;
    }
    return Latin(n)||CJK(n)?n:(p[2].Length>0?p[2]:n);
 }
 public static void Run(string zip,string output) {
    var data=new MemoryStream[Tiles*Levels];
    var writers=new BinaryWriter[Tiles*Levels];
    var counts=new int[Tiles*Levels];
    var levels=new long[Levels];long lines=0;
    var ci=CultureInfo.InvariantCulture;
    using(var z=ZipFile.OpenRead(zip)){
      var entry=z.GetEntry("allCountries.txt");if(entry==null)throw new Exception("Missing gazetteer");
      using(var reader=new StreamReader(entry.Open(),Encoding.UTF8,true,1<<20)){
        string line;
        while((line=reader.ReadLine())!=null){
          lines++;
          if(lines%2000000==0)Console.WriteLine("Read "+lines+" records");
          var p=line.Split('\t');if(p.Length<19||p[6]!="P")continue;
          string code=p[7];
          if(code=="PPLH"||code=="PPLQ"||code=="PPLW"||code=="PPLX"||code=="PPLCH"||code=="PPLHC")continue;
          double lat,lon;long population;
          if(!double.TryParse(p[4],NumberStyles.Float,ci,out lat)||!double.TryParse(p[5],NumberStyles.Float,ci,out lon)||lat< -90||lat>90||lon< -180||lon>180)continue;
          if(!long.TryParse(p[14],out population))population=0;
          bool capital=code=="PPLC",admin=code.StartsWith("PPLA",StringComparison.Ordinal);
          int level=capital||code=="PPLA"||population>=100000?0:(admin||population>=1000?1:2);
          string name=Choose(p);if(String.IsNullOrWhiteSpace(name))continue;
          var bytes=Encoding.UTF8.GetBytes(name);if(bytes.Length>512)continue;
          string en=Latin(p[1])?p[1]:p[2];
          if(String.IsNullOrWhiteSpace(en))en=name;
          var english=en==name?new byte[0]:Encoding.UTF8.GetBytes(en);
          if(english.Length>512)english=new byte[0];
          int x=Math.Max(0,Math.Min(359,(int)Math.Floor(lon+180.0))), y=Math.Max(0,Math.Min(179,(int)Math.Floor(lat+90.0)));
          int ix=(y*360+x)*Levels+level;
          if(data[ix]==null){data[ix]=new MemoryStream();writers[ix]=new BinaryWriter(data[ix]);}
          var w=writers[ix];w.Write((float)lon);w.Write((float)lat);w.Write((uint)Math.Max(0,Math.Min((long)UInt32.MaxValue,population)));w.Write((byte)(capital?2:admin?1:0));w.Write((ushort)bytes.Length);w.Write((ushort)english.Length);w.Write(bytes);w.Write(english);
          counts[ix]++;levels[level]++;
        }
      }
    }
    long count=levels[0]+levels[1]+levels[2];if(count<1000000)throw new Exception("Incomplete GeoNames data: "+count);
    using(var stream=File.Create(output))
    using(var w=new BinaryWriter(stream)){
      w.Write(0x32504647u);w.Write(Tiles);w.Write((uint)count);
      long offset=12+16L*Tiles*Levels;
      for(int i=0;i<data.Length;i++){int bytes=data[i]==null?0:(int)data[i].Length;w.Write(offset);w.Write(bytes);w.Write(counts[i]);offset+=bytes;}
      for(int i=0;i<data.Length;i++)if(data[i]!=null){data[i].WriteTo(stream);data[i].Dispose();}
    }
    Console.WriteLine("Cities "+levels[0]+", towns "+levels[1]+", villages/small settlements "+levels[2]+", total "+count+"; "+new FileInfo(output).Length+" bytes");
 }
}
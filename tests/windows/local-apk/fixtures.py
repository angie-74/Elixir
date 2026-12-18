import hashlib,json,os,secrets,subprocess,sys,tempfile,zipfile
from pathlib import Path
sdk,ndk,jdk,fixtures,out=map(lambda p:Path(p).resolve(),sys.argv[1:])
out.mkdir(exist_ok=True)
env={**os.environ,"ELIXIR_FIXTURE_KS_PASS":secrets.token_hex(24)}
def command(*args):
    subprocess.run([str(a) for a in args],check=True,env=env,stdout=subprocess.DEVNULL)
tools=max((p for p in (sdk/"build-tools").iterdir() if p.is_dir() and p.name.replace(".","").isdigit() and (p/"lib/apksigner.jar").is_file()),key=lambda p:tuple(map(int,p.name.split("."))))
def signer(*args):
    command(jdk/"bin"/"java.exe","-jar",tools/"lib"/"apksigner.jar",*args)
with tempfile.TemporaryDirectory(prefix="fixtures-",dir=out) as folder:
    temp=Path(folder)
    jar=max((p for p in (sdk/"platforms").glob("android-*/android.jar") if p.parent.name[8:].isdigit() and int(p.parent.name[8:])>=34),key=lambda p:int(p.parent.name[8:]))
    def key(name):
        cert=temp/(name+".der")
        store=temp/(name+".p12")
        common=["-storetype","PKCS12","-keystore",store,"-storepass:env","ELIXIR_FIXTURE_KS_PASS","-alias","fixture"]
        command(jdk/"bin"/"keytool.exe","-genkeypair",*common,"-keyalg","RSA","-keysize",2048,"-dname","CN=Elixir synthetic "+name,"-validity",2,"-noprompt")
        command(jdk/"bin"/"keytool.exe","-exportcert",*common,"-file",cert)
        return hashlib.sha256(cert.read_bytes()).hexdigest()
    known=key("known")
    unknown=key("unknown")
    (out/"pins.json").write_text(json.dumps({"schema_version":1,"package":"com.roblox.client","trusted_sha256":[known]}))
    (out/"known.txt").write_text(known)
    (out/"unknown.txt").write_text(unknown)
    def manifest(name,source):
        root=temp/name
        root.mkdir()
        path=root/"AndroidManifest.xml"
        path.write_text(source,encoding="utf-8")
        command(tools/"aapt2.exe","link","-I",jar,"--manifest",path,"-o",root/"manifest.apk")
        with zipfile.ZipFile(root/"manifest.apk") as f:
            return f.read("AndroidManifest.xml")
    base=(fixtures/"AndroidManifest.base.xml").read_text(encoding="utf-8-sig")
    main=manifest('base',base)
    split=manifest('split',(fixtures/"AndroidManifest.split.xml").read_text(encoding="utf-8-sig"))
    wrong=manifest('wrong',base.replace('com.roblox.client','com.example.elixir.fixture'))
    targets={"x86_64":"x86_64-linux-android24","arm64-v8a":"aarch64-linux-android24"}
    for abi,target in targets.items():
        command(ndk/"clang.exe","--target="+target,"-fPIC","-shared","-nostdlib","-Wl,--build-id=sha1","-Wl,-soname,libroblox.so",fixtures/"fixture_libroblox.c","-o",temp/(abi+".so"))
    def apk(name,who="unknown",identity=main,abi="x86_64",marker=b"fixture-marker.payload"):
        unsigned=temp/(name+"-unsigned.apk")
        aligned=temp/(name+"-aligned.apk")
        path=out/(name+".apk")
        with zipfile.ZipFile(unsigned,"w",compression=zipfile.ZIP_STORED) as z:
            z.writestr("AndroidManifest.xml",identity)
            if identity!=split:z.writestr("assets/content/fixture.txt",marker)
            for arch in abi.split(","):
                if arch:z.write(temp/(arch+".so"),"lib/"+arch+"/libroblox.so")
        command(tools/"zipalign.exe","-p","4",unsigned,aligned)
        if not who:
            path.write_bytes(aligned.read_bytes())
            return
        args=["sign","--v1-signing-enabled","false","--v2-signing-enabled","true","--v3-signing-enabled","false" if "+" in who else "true","--v4-signing-enabled","false","--out",path]
        for j,s in enumerate(who.split("+")):
            if j:args+=["--next-signer"]
            args+=["--ks",temp/(s+".p12"),"--ks-type","PKCS12","--ks-key-alias","fixture","--ks-pass","env:ELIXIR_FIXTURE_KS_PASS"]
        signer(*args,aligned)
        signer("verify",path)
    apk("known","known")
    apk("unknown")
    apk("replaced",marker=b"fixture-replacement")
    apk("arm",abi="arm64-v8a")
    apk("known_arm","known",abi="arm64-v8a")
    apk("dual",abi="arm64-v8a,x86_64")
    apk("known_dual","known",abi="arm64-v8a,x86_64")
    apk("wrong",identity=wrong)
    apk("unsigned",who="")
    apk("base_unk",abi="")
    apk("base_known","known",abi="")
    apk("split_unk",identity=split)
    apk("split_known","known",identity=split)
    apk("multi","known+unknown")
    broken=(out/"unknown.apk").read_bytes()
    assert broken.count(b"fixture-marker.payload")==1
    (out/"broken.apk").write_bytes(broken.replace(b"fixture-marker.payload",b"fixture-Marker.payload"))
    for name,components in [("unknown.xapk",["unknown"]),("unknown.apkm",["base_unk","split_unk"]),("known.apkm",["base_known","split_known"])]:
        with zipfile.ZipFile(out/name,"w",compression=zipfile.ZIP_STORED) as z:
            for c in components:z.write(out/(c+".apk"),c+".apk")
    print("Generated inert synthetic fixtures. No APK has been executed.")

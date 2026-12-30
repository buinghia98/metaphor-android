// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

/** Desktop test of the Metaphor app's pure classes: the dump, the PKGs, the build's command line. Arguments: the PKG tool,
 *  a folder with synthetic PKGs (base.pkg, update.pkg, addon.pkg, retail.pkg and expect/), a work folder, optionally a
 *  real dump folder (read only) and a bb-prepare with the reference image. */
public final class MtTest {
    static int checks, failed;
    static void check(boolean ok,String what) { ++checks; if (!ok) { ++failed; System.out.println("FAIL: "+what); } }

    static void write(File f,String text) throws Exception { f.getParentFile().mkdirs(); Files.write(f.toPath(),text.getBytes("UTF-8")); }
    /** A param.sfo with string values. */
    static void sfo(File folder,String... kv) throws Exception {
        java.io.ByteArrayOutputStream keys=new java.io.ByteArrayOutputStream(), data=new java.io.ByteArrayOutputStream();
        int n=kv.length/2;
        java.nio.ByteBuffer b=java.nio.ByteBuffer.allocate(4096).order(java.nio.ByteOrder.LITTLE_ENDIAN);
        b.put(new byte[]{0,'P','S','F'}).putInt(0x101).position(20);
        for (int i=0;i<n;++i) {
            byte[] v=(kv[2*i+1]+"\0").getBytes("UTF-8");
            b.putShort((short)keys.size()).putShort((short)0x204).putInt(v.length).putInt(v.length).putInt(data.size());
            keys.write((kv[2*i]+"\0").getBytes("UTF-8")); data.write(v);
        }
        int keyStart=b.position(), dataStart=(keyStart+keys.size()+3)&~3;
        b.put(keys.toByteArray()).position(dataStart); b.put(data.toByteArray());
        b.putInt(8,keyStart).putInt(12,dataStart).putInt(16,n);
        File f=new File(folder,"sce_sys/param.sfo"); f.getParentFile().mkdirs();
        Files.write(f.toPath(),java.util.Arrays.copyOf(b.array(),b.position()));
    }

    /** The folder of versions up to 0.7 moves along once, and never over a new one. */
    static void oldFolder(File files) throws Exception {
        write(new File(files,"bbport/user/savedata/a.bin"),"save"); write(new File(files,"bbport/bbport.ini"),"preset=3"); write(new File(files,"bbport/bbport.default.ini"),"x");
        write(new File(files,"home/bbport/n"),"n");
        check(OldFolder.move(files),"the old folder moves");
        check(new String(Files.readAllBytes(new File(files,"metaphor/user/savedata/a.bin").toPath())).equals("save"),"the save moved along");
        check(new String(Files.readAllBytes(new File(files,"metaphor/metaphor.ini").toPath())).equals("preset=3"),"the settings moved along");
        check(!new File(files,"bbport").exists() && !new File(files,"metaphor/bbport.default.ini").exists() && new File(files,"home/metaphor/n").isFile(),"nothing of the old name is left");
        check(!OldFolder.move(files),"only once");
        write(new File(files,"bbport/user/savedata/a.bin"),"older");
        check(!OldFolder.move(files) && new String(Files.readAllBytes(new File(files,"metaphor/user/savedata/a.bin").toPath())).equals("save"),"never over a new folder");
    }
    /** The game is started once Android gives the app the fast cores. */
    static void cpuGroup() throws Exception {
        String slow="4:memory:/\n3:cpuset:/background\n2:cpu:/background\n0::/uid_1/pid_2\n", fast=slow.replace("/background","/top-app");
        check("background".equals(CpuGroup.of(slow)) && "top-app".equals(CpuGroup.of(fast)) && "".equals(CpuGroup.of("3:cpuset:/\n")) && CpuGroup.of("0::/x\n")==null && CpuGroup.of(null)==null,"the group of cores is read");
        check(CpuGroup.slow("background") && CpuGroup.slow("system-background") && !CpuGroup.slow("top-app") && !CpuGroup.slow("foreground") && !CpuGroup.slow("") && !CpuGroup.slow(null),"slow groups");
        int[] reads={0};
        String line=CpuGroup.await(() -> ++reads[0]<4 ? slow : fast,8000);
        check(reads[0]==4 && line.contains("top-app, after 150 ms") && !line.contains("slow"),"waits for the fast cores: "+line);
        line=CpuGroup.await(() -> slow,100);
        check(line.contains("background") && line.contains("slow cores only"),"starts all the same in the end: "+line);
        check(CpuGroup.await(() -> null,8000).contains("(unknown)"),"no wait where the group cannot be read");
    }
    public static void main(String[] args) throws Exception {
        oldFolder(new File(args[2]+"-old"));
        cpuGroup();
        File tool=new File(args[0]), pkgs=new File(args[1]), work=new File(args[2]);

        // ---- an extracted dump, the update separate
        File dump=new File(work,"dump");
        File game=new File(dump,"game/CUSA47038"), update=new File(dump,"update/CUSA47038"), addon=new File(dump,"dlc-01/CUSA47038");
        sfo(game,"TITLE_ID","CUSA47038","APP_VER","01.00","CATEGORY","gd");
        for (String f:new String[]{"eboot.bin","sce_module/libc.prx","sce_module/libSceFios2.prx","sce_module/libSceNpCppWebApi.prx","data.cpk","sce_sys/icon"}) write(new File(game,f),"base "+f);
        sfo(update,"TITLE_ID","CUSA47038","APP_VER","01.09","CATEGORY","gp");
        write(new File(update,"eboot.bin"),"update eboot"); write(new File(update,"patch.cpk"),"patch");
        sfo(addon,"TITLE_ID","CUSA47038","CATEGORY","ac","CONTENT_ID","UP0000-CUSA47038_00-SYNTHETICDLC0001");
        write(new File(addon,"base.cpk"),"addon data");
        MtDump.Found found=MtDump.scan(dump);
        check(found.game!=null && found.update!=null && found.addons.size()==1,"scan finds game, update, add-on");
        check(MtDump.problem(found)==null,"a whole dump is accepted: "+MtDump.problem(found));
        check("SYNTHETICDLC0001".equals(found.addons.get(0).label) && found.addons.get(0).dir.equals(addon),"add-on folder and label");
        check("01.09".equals(found.version()) && "01.09".equals(NativeCpu.identity(found.update)[1]),"the update's version");
        File copy=new File(work,"gamecopy");
        check(AotBuild.copyGameFiles(found.game,found.update,copy)==null,"the build's files");
        check(new String(Files.readAllBytes(new File(copy,"eboot.bin").toPath())).equals("update eboot"),"the build takes the update's eboot");
        check(new File(copy,"sce_module/libSceNpCppWebApi.prx").isFile(),"and the game's modules");
        found.update=null; found.updateVersion=null;
        check(String.valueOf(MtDump.problem(found)).contains("update 1.09"),"missing update is told");
        found=MtDump.scan(dump); new File(game,"sce_module/libSceNpCppWebApi.prx").delete();
        check(String.valueOf(MtDump.problem(found)).contains("libSceNpCppWebApi.prx"),"missing module is told");
        File other=new File(work,"other"); sfo(other,"TITLE_ID","CUSA00001","APP_VER","01.00","CATEGORY","gd");
        check(String.valueOf(MtDump.problem(MtDump.scan(other))).contains("CUSA00001"),"another game is told");

        // ---- PKGs
        List<File> files=new ArrayList<>();
        for (String n:new String[]{"addon.pkg","update.pkg","base.pkg"}) files.add(new File(pkgs,n));
        List<MtPkg.Pkg> plan=MtPkg.plan(files);
        check(plan.size()==3 && plan.get(0).category.equals("gd") && plan.get(1).category.equals("gp") && plan.get(2).category.equals("ac"),"plan order");
        try { MtPkg.plan(files.subList(0,1)); check(false,"add-on alone accepted"); } catch (MtPkg.Problem p) { check(p.getMessage().contains("game's PKG is missing"),p.getMessage()); }
        try { List<File> no=new ArrayList<>(files); no.remove(1); MtPkg.plan(no); check(false,"no update accepted"); }
        catch (MtPkg.Problem p) { check(p.getMessage().contains("update PKG for version 1.09 is missing"),p.getMessage()); }
        File dest=new File(work,"unpacked"), user2=new File(work,"user2");
        for (MtPkg.Pkg p:plan) MtPkg.unpack(tool,p,MtPkg.target(p,dest,user2),(d,t,s) -> {},() -> false);
        File expect=new File(pkgs,"expect/base.cpk");
        for (MtPkg.Pkg p:plan) {
            File t=MtPkg.target(p,dest,user2);
            check(MtPkg.done(p,t) && new File(t,"base.cpk").length()==expect.length(),"unpacked "+p.category);
        }
        check(new File(user2,"addcont/CUSA47038/SYNTHETICDLC0001/base.cpk").isFile(),"add-on from PKG in place");
        check(dest.list().length==2,"no staging left: "+java.util.Arrays.toString(dest.list()));
        try {
            MtPkg.Pkg retail=MtPkg.read(new File(pkgs,"retail.pkg"));
            MtPkg.unpack(tool,retail,MtPkg.target(retail,new File(work,"r"),new File(work,"user3")),(d,t,s) -> {},() -> false);
            check(false,"retail accepted");
        } catch (MtPkg.Problem p) { check(p.getMessage().contains("encrypted for a retail PS4"),p.getMessage()); }

        // ---- the title setting in the shared classes
        check(NativeCpu.SO.equals("libmtaot.so") && NativeCpu.JSON.equals("libmtaot.json"),"library names");
        List<String> cmd=AotBuild.command("tool","boot","game","bundle",null,"work",3,true,null);
        check(!cmd.contains("--variants") && cmd.contains("work/libmtaot.so"),"command: "+cmd);
        check(AotBuild.chooseJobs(5,12L<<20)<=3,"at most 3 jobs");

        // ---- optionally: the real dump (read only) and the image bb-prepare makes from the view
        if (args.length>3) {
            MtDump.Found real=MtDump.scan(new File(args[3]));
            check(real.game!=null && real.update!=null && MtDump.problem(real)==null,"real dump: "+MtDump.problem(real));
            System.out.println("real dump: "+real.addons.size()+" add-ons, version "+real.version());
            File data=new File(work,"data");
            Process p=new ProcessBuilder(args[4],real.game.getPath(),data.getPath(),real.update.getPath()).redirectErrorStream(true).redirectOutput(new File(work,"prepare.log")).start();
            check(p.waitFor()==0,"bb-prepare on the game and update folders");
            File image=new File(data,"boot-linked.bin");
            check(image.isFile() && java.util.Arrays.equals(Files.readAllBytes(image.toPath()),Files.readAllBytes(new File(args[5]).toPath())),"image equals the reference");
            check(NativeCpu.imageHash(image).length()==16,"image hash");
        }
        System.out.println(checks+" checks, "+failed+" failed");
        System.exit(failed==0 ? 0 : 1);
    }
}

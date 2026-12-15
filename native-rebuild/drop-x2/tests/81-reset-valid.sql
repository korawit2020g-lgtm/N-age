SET NOCOUNT ON;
IF OBJECT_ID(N'dbo.NageNpcDropX2Rows',N'U') IS NOT NULL DROP TABLE dbo.NageNpcDropX2Rows;
IF OBJECT_ID(N'dbo.NageNpcDropX2Batches',N'U') IS NOT NULL DROP TABLE dbo.NageNpcDropX2Batches;
TRUNCATE TABLE dbo.NpcDrop;
DELETE dbo.npcinfo;
DELETE dbo.BossQuest;
INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(101,'Normal-A','Normal-A',1,0,1,0,1);
INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(102,'Normal-B','Normal-B',1,0,2,0,1);
INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(900,'ProtectedBoss','ProtectedBoss',99,0,3,0,0);
INSERT dbo.BossQuest(npcpropid,map,npc_cnt) VALUES(900,1,1);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'Item-A',1001,1000000,11,22,3);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'Item-B',1002,2000000,33,44,4);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'Money',45001,3000000,100,200,37);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(1,'Class90',45002,1000000,300,700,99);
INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(3,'ProtectedBoss',3001,4000000,77,88,9);
DECLARE @i int;SET @i=0;WHILE @i<50 BEGIN
 INSERT dbo.NpcDrop(dropid,npcName,itemid,prob,minMoney,maxMoney,gop) VALUES(2,'Native50',2000+@i,1,5,6,7);
 SET @i=@i+1;END;

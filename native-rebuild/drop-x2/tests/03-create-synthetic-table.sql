CREATE TABLE dbo.NpcDrop(di int IDENTITY(1,1) NOT NULL PRIMARY KEY,
dropid int NOT NULL,npcName char(16) NOT NULL,itemid int NOT NULL,prob int NOT NULL,
minMoney int NOT NULL,maxMoney int NOT NULL,gop int NOT NULL);
/* Forecast only the leading edge of the clipped or wrapped field grid.
 * Resolve the indices on the game thread, while the mapper owns the grid.
 * Previous coordinates are only hints. A warp or a new map cannot change
 * which bytes are returned for any request. */
extern void ctr_land_hint(unsigned member);
static void ctr_land_edge(const FieldG3dMapper *map,int x,int z,int firstCol,int firstRow,int wrap)
{
    static int prevX,prevZ,prevCol,prevRow,prevDir;
    if (map->mapArchiveId!=8 || !map->blockGrid || !map->cols || !map->rows) return;
    int w=map->gridWidth,h=map->gridDepth;
    if (w<1 || h<1 || firstCol < -256 || firstCol>w || firstRow < -256 || firstRow>h) return;
    int dx=(x>prevX)-(x<prevX),dz=(z>prevZ)-(z<prevZ);
    prevX=x; prevZ=z;
    int dir=dx+3*dz;
    if (!dir || (prevDir==dir && prevCol==firstCol && prevRow==firstRow)) return;
    prevDir=dir; prevCol=firstCol; prevRow=firstRow;
    for (unsigned axis=0;axis<2;++axis) {
        if (axis ? !dz : !dx) continue;
        int count=axis ? map->cols : map->rows;
        for (int i=0;i<count && i<4;++i) {
            int col=firstCol+(axis ? i : dx>0 ? map->cols : -1);
            int row=firstRow+(axis ? dz>0 ? map->rows : -1 : i);
            if (wrap) {
                col%=w; if (col<0) col+=w;
                row%=h; if (row<0) row+=h;
            } else if ((unsigned)col>=(unsigned)w || (unsigned)row>=(unsigned)h) continue;
            unsigned cell=(unsigned)row*w+col;
            if (cell>=map->blockCount) continue;
            unsigned member=map->blockGrid[cell].mapModelIndex;
            if (member<65535) ctr_land_hint(member);
        }
    }
}

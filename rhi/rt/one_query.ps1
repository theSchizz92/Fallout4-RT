# The shaders whose rays share one RayQuery (rt_common.hlsli, RT_QUERY), by the header they are built into: the options dxc gets
# for one of them. A shader that traces nothing must not be in here: dxc refuses a query nobody uses.
function OneQuery([string]$header)
{
    if ($header -match '^rt_(gi_trace|gi_checker|shadow|lights_trace|refl_trace|refl_water|restir_sample|restir_spatial|cache_update|fog_light)_cs\.h$') { '-D'; 'RT_ONE_QUERY' }
}
